#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "RedSquirrelFlowGraph.h"

namespace redsquirrel
{
	// Flow files in the layout of APACE's process definitions:
	//   <APACE FileType="RedSquirrelFlow" Version="1.0"><flow><name/><description/><nodes>
	//     <item><nodeType>NodeApproval</nodeType><id>4</id><name>Approve plan</name><maxVisits>3</maxVisits>
	//       <connections><item>out=1|in=1|node=5</item></connections><nodePosition>X=100.0|Y=50.0</nodePosition>
	//       <properties><value>plan</value></properties></item>
	// Optional: <section>, <stage>beta</stage> and <tags><item>pr</item></tags> on the flow, and <dsl>ts.query:perf</dsl> on a
	// node made from the one-line format. Connections live on the source node, as in APACE.
	std::string FlowToXml(const FlowGraph& flow);
	bool SaveFlow(const FlowGraph& flow, const std::filesystem::path& file);

	struct LoadedFlow
	{
		std::unique_ptr<FlowGraph> flow;   // empty when the file could not be read at all
		std::vector<std::string> warnings; // unknown node types, broken links, unknown settings
	};

	LoadedFlow FlowFromXml(const FlowRegistry& registry, const std::string& xml);
	LoadedFlow LoadFlow(const FlowRegistry& registry, const std::filesystem::path& file);
}
