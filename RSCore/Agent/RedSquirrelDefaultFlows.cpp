#include "RedSquirrelDefaultFlows.h"

#include "RedSquirrelFlowRegistry.h"
#include "RedSquirrelLog.h"

namespace redsquirrel
{
	namespace
	{
		void Link(FlowGraph& flow, NodeId source, PinId outputPin, NodeId target)
		{
			const std::string problem = flow.Connect(source, outputPin, target, kPin1);
			if (!problem.empty())
				Log(LogLevel::Error, "Default flow '" + flow.name + "': " + problem);
		}

		FlowNode* AddAgent(FlowGraph& flow, const std::string& name, Position position, const std::string& instructions,
			const std::string& inputs, const std::string& output)
		{
			FlowNode* agent = flow.Add("NodeAgent", name, position);
			agent->Property("instructions")->value = instructions;
			agent->Property("inputs")->value = inputs;
			agent->Property("output")->value = output;
			return agent;
		}

		FlowNode* AddApproval(FlowGraph& flow, const std::string& name, Position position, const std::string& value, const std::string& noteTo)
		{
			FlowNode* approval = flow.Add("NodeApproval", name, position);
			approval->Property("value")->value = value;
			approval->Property("noteTo")->value = noteTo;
			return approval;
		}
	}

	std::unique_ptr<FlowGraph> MakeAskFlow(const FlowRegistry& registry)
	{
		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = "Ask";
		flow->description = "Answers a question about the code, checking facts with the code tools.";
		const FlowNode* answer = AddAgent(*flow, "Answer", { 200, 0 },
			"You answer questions about this C++ code base. The context holds search results that may help; check facts "
			"with the tools before you state them. Name files and lines, keep the answer short, and say what is uncertain.",
			"history\nquestion\ncontext", "answer");
		Link(*flow, kStartNodeId, kPin1, answer->id);
		Link(*flow, answer->id, kPin1, kEndNodeId);
		return flow;
	}

	std::unique_ptr<FlowGraph> MakeBuildFlow(const FlowRegistry& registry)
	{
		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = "Build";
		flow->description = "Plans a change, waits for approval, writes it as a diff, waits for approval again and commits it on an llmgen/ branch.";
		FlowNode* plan = AddAgent(*flow, "Plan", { 200, 0 },
			"You plan a change to this C++ code base. Read the code the change touches with the tools first. Then write a short "
			"numbered plan: which files and functions change, how, and what could break. Do not write the code yet. "
			"If there is feedback on an earlier plan, write the plan again with it.",
			"history\nquestion\ncontext\nplan\nplanFeedback", "plan");
		plan->Property("provider")->value = "strong";   // planning is the hard part; falls back to the standard model
		const FlowNode* approvePlan = AddApproval(*flow, "Approve plan", { 400, 0 }, "plan", "planFeedback");
		const FlowNode* change = AddAgent(*flow, "Change", { 600, 0 },
			"You make the approved change to this C++ code base. Read every place you change with the tools first, then reply "
			"with one line that sums up the change and a unified diff (--- a/path, +++ b/path, @@ hunks) with three lines of "
			"context. Follow the style of the surrounding code. If there is feedback on an earlier diff, write it again with it.",
			"question\nplan\ndiff\nchangeFeedback", "diff");
		const FlowNode* approveChange = AddApproval(*flow, "Approve change", { 800, 0 }, "diff", "changeFeedback");
		FlowNode* apply = flow->Add("NodeTool", "Apply", { 1000, 0 });
		apply->Property("tool")->value = "apply_diff";
		apply->Property("arguments")->value = R"({ "diff": "{{diff}}" })";
		apply->Property("output")->value = "applied";

		Link(*flow, kStartNodeId, kPin1, plan->id);
		Link(*flow, plan->id, kPin1, approvePlan->id);
		Link(*flow, approvePlan->id, kPin1, change->id);   // Approved
		Link(*flow, approvePlan->id, kPin2, plan->id);     // Rejected: plan again with the note
		Link(*flow, change->id, kPin1, approveChange->id);
		Link(*flow, approveChange->id, kPin1, apply->id);
		Link(*flow, apply->id, kPin1, kEndNodeId);
		Link(*flow, approveChange->id, kPin2, change->id);
		return flow;
	}

	std::unique_ptr<FlowGraph> MakeReviewFlow(const FlowRegistry& registry)
	{
		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = "Review";
		flow->description = "Reads a branch without a model (diff, checks, callers), then a strong model writes the review as an Atlas page.";
		FlowNode* read = flow->Add("NodeTool", "Read the branch", { 200, 0 });
		read->Property("tool")->value = "review_changes";
		read->Property("arguments")->value = R"({ "head": "{{question}}", "format": "brief_full" })";
		read->Property("output")->value = "brief";
		FlowNode* write = AddAgent(*flow, "Write the review", { 400, 0 },
			"You review a branch of this C++ code base. The brief holds the diff, the changed functions with their callers and what "
			"RedSquirrel's checks found; read code with the tools where the brief is not enough. Answer with the page the brief asks for.",
			"question\nbrief", "answer");
		write->Property("provider")->value = "strong";
		Link(*flow, kStartNodeId, kPin1, read->id);
		Link(*flow, read->id, kPin1, write->id);
		Link(*flow, write->id, kPin1, kEndNodeId);
		return flow;
	}

	std::unique_ptr<FlowGraph> MakeReviewPageFlow(const FlowRegistry& registry)
	{
		auto flow = std::make_unique<FlowGraph>(registry);
		flow->name = kReviewPageFlowName;
		flow->description = "Reads a branch and writes its review page without a model: the diff, the checks, who the changes reach.";
		FlowNode* read = flow->Add("NodeTool", "Write the page", { 200, 0 });
		read->Property("tool")->value = "review_changes";
		read->Property("arguments")->value = R"({ "head": "{{question}}", "format": "page" })";
		read->Property("output")->value = "answer";
		Link(*flow, kStartNodeId, kPin1, read->id);
		Link(*flow, read->id, kPin1, kEndNodeId);
		return flow;
	}
}
