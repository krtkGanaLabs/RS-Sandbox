#pragma once
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelFlowIds.h"

namespace redsquirrel
{
	// What a flow hands between nodes. Any joins everything; the rest are checked when a wire is made.
	enum class PortType { Any, Text, Number, Bool, List, Files, Diff, Findings, Json };
	const char* PortTypeName(PortType type);              // "any", "text", "number", "bool", "list", "files", "diff", "findings", "json"
	PortType PortTypeFrom(const std::string& name);       // unknown: Any
	// Whether an output of type `from` may feed an input of type `to`, and why not when it may not ("a diff is not a number").
	// Allowed besides equal types and Any: Number/Bool/List/Files/Diff/Findings/Json -> Text (written as text), Files -> List.
	bool PortsCompatible(PortType from, PortType to, std::string* why = nullptr);

	// One data input or output of a node. settingKey names the node's own setting that holds the context key the value is
	// read from (inputs) or written to (outputs), e.g. "from" / "into": a wire binds both ends to one generated key, so old
	// nodes that read and write FlowContext::values work unchanged.
	struct DataPortSpec
	{
		std::string name;         // stable id inside the node: "text", "files", "plan"
		std::string label;        // shown on the pin
		PortType type = PortType::Any;
		std::string settingKey;   // the node setting that names the context key; empty: the port name is the key
		bool required = false;    // inputs only: a run refuses when neither a wire nor the setting gives it
		std::string tooltip;
	};

	// The one declaration of a node type: the palette, the inspector, the link checks, the docs panel and the file format
	// read it. type is the key saved in flow files and never changes ("NodeApproval"); id is the readable dotted name.
	struct NodeSpec
	{
		std::string type;          // "NodeApproval"
		std::string id;            // "flow.approval"
		std::string title;         // "Approval"
		std::string category;      // Flow, Logic, Loop, Data, Git, Code, Tests, PR, AI, Agent, Human, Files, APACE, Tools, ADO
		std::string summary;       // one line, starts with a verb
		std::string docs;          // a paragraph for the docs panel
		int version = 1;           // bumped when the settings or ports change; files keep the version they were saved with
		std::vector<DataPortSpec> inputs;
		std::vector<DataPortSpec> outputs;
		bool forUser = true;       // Start and End are made by the flow, not by a person
		const DataPortSpec* Input(const std::string& name) const;
		const DataPortSpec* Output(const std::string& name) const;
	};

	class NodeSpecRegistry
	{
	public:
		void Register(NodeSpec spec);                           // replaces a spec with the same type
		const NodeSpec* Find(const std::string& type) const;    // by type key ("NodeApproval") or id ("flow.approval")
		std::vector<const NodeSpec*> All() const;               // by category, then title
		std::vector<std::string> Categories() const;            // in palette order
	private:
		std::map<std::string, NodeSpec> byType;
		std::map<std::string, std::string> typeOfId;
	};

	// The specs of every built-in node type (RedSquirrelFlowSpecTable.cpp). Built once.
	const NodeSpecRegistry& BuiltInNodeSpecs();

	// A data wire: one node's output port into another node's input port.
	struct DataWire
	{
		NodeId fromNode = 0;
		std::string fromPort;
		NodeId toNode = 0;
		std::string toPort;
		bool operator==(const DataWire& other) const = default;
	};
	// The context key a wire binds both ends to: "w<fromNode>.<fromPort>".
	std::string WireKey(const DataWire& wire);
}
