#pragma once

#include <filesystem>
#include <memory>
#include <string>
#include <vector>

#include "RedSquirrelFlowGraph.h"

namespace redsquirrel
{
	// Flow files, schema 2 (what FlowToXml writes; everything sorted so two saves are byte-identical and diffs show logic):
	//   <RedSquirrelFlow schema="2"><name/><description/>[<section/><stage/><tags><tag/></tags>]
	//     <nodes><node id="4" type="NodeApproval" version="1"><name/><maxVisits/>[<dsl/>]
	//       <settings><setting key="value">plan</setting></settings><links><link out="1" in="1" to="5"/></links></node></nodes>
	//     <wires><wire from="3" fromPort="summary" to="4" toPort="value"/></wires>
	//     <layout><node id="4" x="100.0" y="50.0"/></layout></RedSquirrelFlow>
	// Schema 1 files (<APACE FileType="RedSquirrelFlow" Version="1.0"><flow>...) still load, and are migrated: a data key
	// that already has the wire form "w<node>.<port>" becomes a wire; other keys stay as they are and get a note.
	std::string FlowToXml(const FlowGraph& flow);
	bool SaveFlow(const FlowGraph& flow, const std::filesystem::path& file);

	struct LoadedFlow
	{
		std::unique_ptr<FlowGraph> flow;   // empty when the file could not be read at all
		std::vector<std::string> warnings; // unknown node types, broken links and wires, unknown settings
		std::vector<std::string> notes;    // what the migration of a schema 1 file kept as it was
		int schema = 0;                    // 1 or 2; 0 when the file could not be read
	};

	LoadedFlow FlowFromXml(const FlowRegistry& registry, const std::string& xml);
	LoadedFlow LoadFlow(const FlowRegistry& registry, const std::filesystem::path& file);
}
