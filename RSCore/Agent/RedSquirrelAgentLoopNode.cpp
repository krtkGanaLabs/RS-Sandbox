#include "RedSquirrelAgentLoopNode.h"

#include <memory>

#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelLocalModelManager.h"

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

		std::string ValueOf(const FlowContext& context, const std::string& key)
		{
			const auto found = context.values.find(key);
			return (key.empty() || found == context.values.end() ? std::string() : found->second);
		}

		// A real model for a slot: three plain calls (plan, step, check) through the same provider the other model nodes use, or through
		// the local model (the "local" slot), which only ever talks to 127.0.0.1.
		class ProviderAgentModel : public AgentLoopModel
		{
		public:
			using Complete = std::function<ModelTurn(const ChatRequest&)>;
			ProviderAgentModel(Complete complete, std::string slot, bool network)
				: complete(std::move(complete)), slot(std::move(slot)), network(network) {}
			std::string Name() const override { return slot; }
			bool UsesNetwork() const override { return network; }

			AgentModelReply Plan(const std::string& task, const std::string& background, int maxSteps) override
			{
				return Ask("You plan work. Answer with at most " + std::to_string(maxSteps) + " short steps, one per line, without numbers.",
					Prompt(task, background), 512);
			}

			AgentModelReply Work(const std::string& task, const std::string& background, int stepNumber, const std::string& stepText, int attempt,
				const std::string& earlier) override
			{
				std::string prompt = Prompt(task, background) + "\n\n## Finished steps\n" + earlier + "\n\n## Now\nStep " + std::to_string(stepNumber) + ": " + stepText;
				if (attempt > 1)
					prompt += "\n(Try " + std::to_string(attempt) + ": the earlier result did not pass its check.)";
				return Ask("You do one step of a plan. Answer with the result of that step only.", prompt, 1024);
			}

			AgentCheckReply Check(const std::string& task, int stepNumber, const std::string& stepText, const std::string& output) override
			{
				const AgentModelReply reply = Ask("You check one result against its step. Answer PASS or FAIL on the first line, then one short reason.",
					"## Task\n" + task + "\n\n## Step " + std::to_string(stepNumber) + "\n" + stepText + "\n\n## Result\n" + output, 256);
				AgentCheckReply check;
				check.tokens = reply.tokens;
				check.passed = reply.error.empty() && reply.text.rfind("PASS", 0) == 0;
				const std::size_t lineEnd = reply.text.find('\n');
				check.note = reply.error.empty() ? Trimmed(lineEnd == std::string::npos ? std::string() : reply.text.substr(lineEnd + 1)) : reply.error;
				return check;
			}

		private:
			static std::string Prompt(const std::string& task, const std::string& background)
			{
				return ("## Task\n" + task + (background.empty() ? std::string() : "\n\n## Context\n" + background));
			}

			AgentModelReply Ask(const std::string& system, const std::string& prompt, int maxTokens) const
			{
				ChatRequest request;
				request.system = system;
				request.maxTokens = maxTokens;
				request.messages.push_back({ ChatRole::User, prompt, {}, {}, false });
				const ModelTurn turn = complete(request);
				AgentModelReply reply;
				reply.text = turn.text;
				reply.tokens = turn.usage.input + turn.usage.output;
				reply.error = turn.error;
				return reply;
			}

			Complete complete;
			std::string slot;
			bool network;
		};
	}

	void RegisterAgentLoopNode(FlowRegistry& registry)
	{
		registry.Register<NodeAgentLoop>("AI/AgentLoop");
	}

	std::string AgentLoopStateKey(NodeId node)
	{
		return ("_agentloop." + std::to_string(node));
	}

	NodeAgentLoop::NodeAgentLoop()
	{
		name = "Agent loop";   // the title the add menu shows, not the class name
		AddProperty({ "plan", "Plan step", PropertyKind::Toggle, "true", {}, "Plan the task in steps first; off: the task is the only step" });
		AddProperty({ "maxSteps", "Max steps", PropertyKind::Number, "6", {}, "The plan is cut to this many steps" });
		AddProperty({ "maxRetries", "Max retries per step", PropertyKind::Number, "2", {}, "More tries of one step after a failed check" });
		AddProperty({ "mode", "Mode", PropertyKind::Choice, "step", { "step", "auto" },
			"How an agent job (Task) that runs this playbook goes on between steps: step waits for you after every step, auto does all steps and lets you review the commits at the end. "
			"Either way it stops and asks on a failing check, a budget, an approve tool and before your branch moves" });
		AddProperty({ "budget", "Budget", PropertyKind::Number, "20000", {}, "Tokens for the whole run, the plan and every try" });
		AddProperty({ "model", "Model slot", PropertyKind::Choice, "stub", { "stub", "local", "small", "standard", "strong" },
			"stub: no model, deterministic, offline. local: the model on this PC (Settings > Local model); when it is off the rule-based stub answers and the status says so. "
			"The other slots need a connected model" });
		AddProperty({ "escalate", "Escalate to", PropertyKind::Choice, "person", { "person" }, "Who is asked when retries or budget run out" });
		AddProperty({ "task", "Task", PropertyKind::MultilineText, "", {}, "Used when the Task input has no value; {{name}} is replaced by that value" });
		AddProperty({ "taskFrom", "Task from", PropertyKind::Text, "question", {}, "The value holding the task" });
		AddProperty({ "contextFrom", "Context from", PropertyKind::Text, "context", {}, "The value holding the context (optional)" });
		AddProperty({ "resultTo", "Result to", PropertyKind::Text, "answer", {}, "The value that gets the result" });
		AddProperty({ "journalTo", "Journal to", PropertyKind::Text, "agentJournal", {}, "The value that gets the journal, one line per try" });
		AddProperty({ "statusTo", "Status to", PropertyKind::Text, "agentStatus", {}, "The value that gets Done, Waiting for you or Stopped" });
	}

	AgentLoopSettings NodeAgentLoop::Settings() const
	{
		AgentLoopSettings settings;
		settings.plan = Toggle("plan");
		settings.maxSteps = (std::max)(Number("maxSteps", 6), 1);
		settings.maxRetries = (std::max)(Number("maxRetries", 2), 0);
		settings.budget = (std::max)(Number("budget", 20000), 1);
		return settings;
	}

	NodeResult NodeAgentLoop::Execute(FlowContext& context)
	{
		const std::string stateKey = AgentLoopStateKey(id);
		std::string task = ValueOf(context, Text("taskFrom"));
		if (Trimmed(task).empty())
			task = FillValues(Text("task"), context.values);
		const std::string slot = Text("model");
		if (Trimmed(task).empty())
		{
			if (slot != "stub" && slot != "local")
				return "Nothing to work on: wire the Task input or fill in Task";
			task = "(no task given)";   // the stub still walks its plan, so a flow can be tried before its task is written
		}
		const std::string background = ValueOf(context, Text("contextFrom"));

		// The model: the stub needs nothing; "local" is the model on this PC when it is Ready, else the stub with a note; any other slot is a
		// provider of the settings.
		StubAgentModel stub;
		std::unique_ptr<ProviderAgentModel> provider;
		AgentLoopModel* model = &stub;
		std::string byRules;   // why the stub answered a "local" slot
		if (slot == "local")
		{
			LocalModelManager* local = (context.services != nullptr && context.services->localModel != nullptr) ? context.services->localModel : &LocalModelManager::Shared();
			const AnswerChoice choice = ChooseAnswerSource("local", local->State(), local->Message());
			if (choice.local)
			{
				const std::atomic<bool>* cancel = context.cancel;
				provider = std::make_unique<ProviderAgentModel>([local, cancel](const ChatRequest& request) { return local->Complete(request, nullptr, cancel); }, slot, false);
				model = provider.get();
			}
			else
				byRules = choice.note;
		}
		else if (slot != "stub")
		{
			const ChatProvider* chosen = context.services != nullptr ? context.services->Provider(slot) : nullptr;
			if (chosen == nullptr)
				return ("No model for the slot '" + slot + "'; use stub offline");
			const std::atomic<bool>* cancel = context.cancel;
			provider = std::make_unique<ProviderAgentModel>([chosen, cancel](const ChatRequest& request) { return chosen->Complete(request, nullptr, cancel); }, slot, true);
			model = provider.get();
		}

		const AgentLoop loop(Settings(), *model);
		AgentLoopState state;
		const std::optional<AgentLoopState> saved = AgentLoopState::Decode(ValueOf(context, stateKey));
		if (!context.decision.empty())
		{
			// Back from the person's answer: carry on the saved loop, or start again when the saved state is gone.
			if (saved && saved->status == AgentLoopStatus::WaitingForPerson)
			{
				state = *saved;
				if (context.decision == "approved")
					loop.Continue(state);
				else
					loop.Stop(state);
			}
			context.decision.clear();
			context.decisionNote.clear();
		}
		if (state.status == AgentLoopStatus::Idle)
			loop.Run(state, task, background, context.cancel);

		context.values[stateKey] = state.Encode();
		context.values[Text("resultTo")] = state.Result();
		context.values[Text("journalTo")] = (byRules.empty() ? std::string() : byRules + "\n") + state.JournalText();   // the note is the first line
		context.values[Text("statusTo")] = AgentLoopStatusName(state.status);
		if (context.Cancelled())
			return "Cancelled";
		const std::string used = std::to_string(state.tokensUsed) + " of " + std::to_string(state.budgetLimit) + " tokens" + (byRules.empty() ? std::string() : ". " + byRules);
		if (state.status == AgentLoopStatus::WaitingForPerson)
			return { NodeState::Ready, kPin1, "Agent loop needs you: " + state.escalation };
		if (state.status == AgentLoopStatus::Stopped)
		{
			NodeResult stopped{ NodeState::DoneAlt, kPin2, "Stopped by you after " + used };
			stopped.endsRun = true;   // the person's Stop ends the run; the Stopped output being unlinked is no reason to pause
			return stopped;
		}
		return { NodeState::Done, kPin1, "Done: " + std::to_string(state.steps.size()) + " steps, " + used };
	}

	std::vector<std::string> NodeAgentLoop::Problems() const
	{
		std::vector<std::string> problems;
		if (Text("resultTo").empty())
			problems.push_back(name + ": the result goes nowhere (set Result to)");
		if (Text("taskFrom").empty() && Trimmed(Text("task")).empty())
			problems.push_back(name + ": no task");
		return problems;
	}
}
