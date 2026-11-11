#pragma once

#include <filesystem>
#include <ostream>
#include <string>
#include <vector>

namespace redsquirrel
{
	// rs flows <action>: the flow library on the command line, without a model or the index.
	//   catalog                         the one-line step names and the nodes they become
	//   dsl <file.xml | "a>b">          a flow file as one line, or a line read back in canonical form with its problems
	//   import <file> [to=mine|team|<folder>]   a .xml, .json or .txt flow (or a JSON list of them) saved as flow files
	//   list                            the presets by section, with their purpose and rating
	//   lint [file or folder ... | team] checks flows (default: every preset; team: the repository's flows); exit 1 on an error
	//   index <folder>                  writes the presets folder's index.json from its flow files
	//   feedback [<id> rating=N note=..]  shows every preset's feedback, or saves one
	//   pack <folder> to=<folder>       maps a flow pack (flows/, tests/, cards.json): ready, future or reject, and its status
	struct FlowsCliPlaces
	{
		std::filesystem::path repository;     // the repository root
		std::filesystem::path teamFolder;     // <repo>/.redsquirrel/flows
		std::filesystem::path personalFolder; // <data>/Flows
		std::vector<std::filesystem::path> presetFolders;   // where the presets are found, shipped first
		std::filesystem::path userData;       // <data>/UserData, for the testers' feedback
	};

	int RunFlowsCli(const std::vector<std::string>& values, const FlowsCliPlaces& places, bool json, std::ostream& out, std::ostream& err);
}
