#include "RedSquirrelFlowSpec.h"
#include "RedSquirrelCodePrNodes.h"
#include "RedSquirrelGitFileDataNodes.h"
#include "RedSquirrelNightlyNode.h"

#include <cctype>

#include "RedSquirrelAgentLoopNode.h"
#include "RedSquirrelAgentMergeFlow.h"
#include "RedSquirrelAgentNodes.h"
#include "RedSquirrelBenchNodes.h"
#include "RedSquirrelFlowControl.h"
#include "RedSquirrelFlowDsl.h"
#include "RedSquirrelFlowRegistry.h"
#include "RedSquirrelHumanNodes.h"
#include "RedSquirrelLogicNodes.h"
#include "RedSquirrelModelNodes.h"
#include "RedSquirrelPrNodes.h"
#include "RedSquirrelPromptParts.h"

namespace redsquirrel
{
	namespace
	{
		DataPortSpec Port(const char* name, const char* label, PortType type, const char* settingKey, bool required = false, const char* tooltip = "")
		{
			DataPortSpec port;
			port.name = name;
			port.label = label;
			port.type = type;
			port.settingKey = settingKey;
			port.required = required;
			port.tooltip = tooltip;
			return port;
		}

		// "ForEach" -> words "For Each" (spaced) or "for_each" (snake).
		std::string SplitName(const std::string& name, char separator, bool lower)
		{
			std::string split;
			for (std::size_t index = 0; index < name.size(); ++index)
			{
				const unsigned char letter = static_cast<unsigned char>(name[index]);
				if (index > 0 && std::isupper(letter))
					split += separator;
				split += static_cast<char>(lower ? std::tolower(letter) : letter);
			}
			return split;
		}

		// One spec from the menu path ("Loop/ForEach") and the class: type, id, title, category, summary and docs come from them.
		template <class NodeClass>
		NodeSpec Spec(const std::string& path, std::vector<DataPortSpec> inputs = {}, std::vector<DataPortSpec> outputs = {}, bool forUser = true)
		{
			const std::size_t slash = path.rfind('/');
			const std::string name = path.substr(slash + 1);
			NodeSpec spec;
			spec.category = path.substr(0, slash);
			if (spec.category == "Test")
				spec.category = "Tests";
			spec.type = "Node" + name;
			spec.title = SplitName(name, ' ', false);
			spec.id = SplitName(spec.category, '_', true) + "." + SplitName(name, '_', true);
			spec.summary = std::string(NodeClass::typeSummary);
			spec.docs = std::string(NodeClass::typeDescription);
			spec.inputs = std::move(inputs);
			spec.outputs = std::move(outputs);
			spec.forUser = forUser;
			return spec;
		}

		const char* const kKeyedByList = "A list of values, one name per line";
	}

	void RegisterBuiltInNodeSpecs(NodeSpecRegistry& registry)
	{
		// ---- Flow -------------------------------------------------------------------------------------------
		registry.Register(Spec<NodeStart>("Flow/Start", {}, {}, false));
		registry.Register(Spec<NodeEnd>("Flow/End", {}, {}, false));
		registry.Register(Spec<NodePlaceholder>("Flow/Placeholder", {}, {}, false));
		registry.Register(Spec<NodeApproval>("Flow/Approval",
			{ Port("value", "Shows", PortType::Any, "value", true, "The value a person approves or rejects") },
			{ Port("note", "Rejection note", PortType::Text, "noteTo", false, "Why it was rejected") }));
		registry.Register(Spec<NodeBranch>("Flow/Branch",
			{ Port("value", "Value", PortType::Any, "value", true, "The value to look at") }));
		registry.Register(Spec<NodeValue>("Flow/Value", {},
			{ Port("value", "Value", PortType::Text, "output", false, "The text that was written") }));
		registry.Register(Spec<NodeParallel>("Flow/Parallel"));
		registry.Register(Spec<NodeJoin>("Flow/Join"));
		registry.Register(Spec<NodeMerge>("Flow/Merge"));
		registry.Register(Spec<NodeWait>("Flow/Wait"));
		registry.Register(Spec<NodeNote>("Flow/Note"));
		registry.Register(Spec<NodeSubflow>("Flow/Subflow",
			{ Port("inputs", "Reads", PortType::Any, "inputs", false, kKeyedByList) },
			{ Port("outputs", "Hands back", PortType::Any, "outputs", false, kKeyedByList) }));

		// ---- Logic ------------------------------------------------------------------------------------------
		registry.Register(Spec<NodeCompare>("Logic/Compare",
			{ Port("value", "Value", PortType::Any, "value", true, "The value to check") },
			{ Port("result", "Result", PortType::Bool, "writes", false, "true or false") }));
		registry.Register(Spec<NodeAnd>("Logic/And"));
		registry.Register(Spec<NodeOr>("Logic/Or"));
		registry.Register(Spec<NodeNot>("Logic/Not"));
		registry.Register(Spec<NodeSwitch>("Logic/Switch",
			{ Port("value", "Value", PortType::Any, "value", true, "The value to look at") }));

		// ---- Loop -------------------------------------------------------------------------------------------
		registry.Register(Spec<NodeRepeat>("Loop/Repeat", {},
			{ Port("round", "Round", PortType::Number, "roundTo", false, "1, 2, ... during a round") }));
		registry.Register(Spec<NodeForEach>("Loop/ForEach",
			{ Port("items", "Items", PortType::List, "from", false, "A value holding the items; else the Items setting is used") },
			{ Port("item", "Item", PortType::Text, "itemTo", false, "The current item"),
				Port("index", "Number", PortType::Number, "indexTo", false, "1, 2, ... during a round"),
				Port("errors", "Failures", PortType::Text, "errorsTo", false, "One line per failed item") }));
		registry.Register(Spec<NodeWhile>("Loop/While", {},
			{ Port("round", "Round", PortType::Number, "roundTo", false, "1, 2, ... during a round") }));
		registry.Register(Spec<NodeCounter>("Loop/Counter",
			{ Port("count", "Count", PortType::Number, "value", false, "The number it counts in; empty counts as 0") },
			{ Port("count", "Count", PortType::Number, "value", false, "The new number") }));

		// ---- AI ---------------------------------------------------------------------------------------------
		registry.Register(Spec<NodePrompt>("AI/Prompt", {},
			{ Port("answer", "Answer", PortType::Text, "output", false, "The model's answer") }));
		registry.Register(Spec<NodeClassify>("AI/Classify", {},
			{ Port("label", "Label", PortType::Text, "output", false, "The chosen label") }));
		registry.Register(Spec<NodeExtract>("AI/Extract"));   // writes one value per field name, not through a setting
		registry.Register(Spec<NodeSummarize>("AI/Summarize", {},
			{ Port("summary", "Summary", PortType::Text, "output", false, "The shortened text") }));
		{
			NodeSpec agentLoop = Spec<NodeAgentLoop>("AI/AgentLoop",
				{ Port("task", "Task", PortType::Text, "taskFrom", false, "What to work on; else the Task setting"),
					Port("context", "Context", PortType::Text, "contextFrom", false, "A packet or text the steps may use") },
				{ Port("result", "Result", PortType::Text, "resultTo", false, "What the finished steps wrote"),
					Port("journal", "Journal", PortType::List, "journalTo", false, "One line per try: step, state, tokens, note"),
					Port("status", "Status", PortType::Text, "statusTo", false, "Done, Waiting for you or Stopped") });
			agentLoop.title = "Agent loop";
			registry.Register(std::move(agentLoop));
		}

		// ---- Agent ------------------------------------------------------------------------------------------
		registry.Register(Spec<NodeAgent>("Agent/Agent",
			{ Port("inputs", "Reads", PortType::Any, "inputs", false, kKeyedByList) },
			{ Port("answer", "Answer", PortType::Text, "output", false, "The agent's answer") }));
		registry.Register(Spec<NodeTool>("Agent/Tool", {},
			{ Port("result", "Result", PortType::Text, "output", false, "What the tool returned") }));
		registry.Register(Spec<NodeMergeStep>("Agent/MergeStep"));

		// ---- Tools ------------------------------------------------------------------------------------------
		registry.Register(Spec<NodeCommand>("Tools/Command", {},
			{ Port("result", "Result", PortType::Text, "output", false, "The result, or the error"),
				Port("data", "Data", PortType::Json, "dataTo", false, "The result's data") }));
		registry.Register(Spec<NodeScript>("Tools/Script", {},
			{ Port("output", "Output", PortType::Text, "output", false, "What the script printed") }));

		// ---- Human ------------------------------------------------------------------------------------------
		registry.Register(Spec<NodeAsk>("Human/Ask", {},
			{ Port("answer", "Answer", PortType::Text, "output", false, "What the person typed") }));
		registry.Register(Spec<NodeShow>("Human/Show"));

		// ---- Tests ------------------------------------------------------------------------------------------
		registry.Register(Spec<NodeRunSuite>("Test/RunSuite", {},
			{ Port("status", "Status", PortType::Text, "output", false, "passed, failed or aborted") }));
		registry.Register(Spec<NodeAssert>("Test/Assert",
			{ Port("value", "Value", PortType::Any, "value", true, "The value to check") },
			{ Port("result", "Result", PortType::Text, "writes", false, "passed or failed") }));
		registry.Register(Spec<NodeReadback>("Test/Readback", {},
			{ Port("reading", "Reading", PortType::Text, "output", false, "The reply of the read line") }));

		// ---- APACE ------------------------------------------------------------------------------------------
		registry.Register(Spec<NodeAppStart>("APACE/AppStart", {},
			{ Port("status", "Status", PortType::Text, "output", false, "How the start went") }));
		registry.Register(Spec<NodeAppStop>("APACE/AppStop", {},
			{ Port("status", "Status", PortType::Text, "output", false, "How the stop went") }));
		registry.Register(Spec<NodeProcess>("APACE/Process", {},
			{ Port("result", "Result", PortType::Text, "output", false, "How the process ended") }));
		registry.Register(Spec<NodeHookLine>("APACE/HookLine", {},
			{ Port("reply", "Reply", PortType::Text, "output", false, "The reply to the line") }));
		registry.Register(Spec<NodeProbe>("APACE/Probe", {},
			{ Port("environment", "Environment", PortType::Text, "output", false, "simulation or testbench") }));

		// ---- PR and ADO -------------------------------------------------------------------------------------
		registry.Register(Spec<NodeGatherContext>("PR/GatherContext", {},
			{ Port("packet", "Packet", PortType::Text, "output", false, "The gathered context of the pull request") }));
		registry.Register(Spec<NodePromptParts>("PR/PromptParts", {},
			{ Port("prompt", "Prompt", PortType::Text, "output", false, "The prompt made of header, cards and footer") }));
		registry.Register(Spec<NodePostComment>("ADO/PostComment", {},
			{ Port("outbox", "Outbox file", PortType::Text, "output", false, "The file the comment waits in") }));
		RegisterGitFileDataSpecs(registry);
		RegisterNightlySpecs(registry);
		RegisterCodePrSpecs(registry);
	}
}
