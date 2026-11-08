#pragma once

#include <filesystem>
#include <string>
#include <vector>

#include "RedSquirrelChat.h"
#include "RedSquirrelDatabase.h"

namespace redsquirrel
{
	// One entry of the Atlas tree: the repository, a module, a class, a function or a data member.
	struct AtlasItem
	{
		std::string kind;     // repository, module, class, function, field
		std::string name;     // what opens it: a module name or a qualified name
		std::string relPath;
		int line = 0;
		std::string how;      // the link that led here: "may run", "hands over", "writes", ...
		std::string detail;   // a short note: "12 files", a signature, "derived from Axis"
	};

	// A call site or use, with the lines around it as written.
	struct AtlasUse
	{
		std::string user;     // the function that calls or uses the node
		std::string relPath;
		int line = 0;
		std::string how;
		int firstLine = 0;
		std::vector<std::string> lines;
	};

	struct AtlasNode
	{
		AtlasItem item;
		std::vector<std::string> facts;      // signature, bases, derived classes, file, size
		std::vector<AtlasItem> children;     // modules; classes and functions; methods and members; callees
		bool more = false;                   // children were cut at the limit
		int codeFirstLine = 0;
		std::vector<std::string> code;       // the definition as written, empty for modules
		bool codeCut = false;
		std::vector<AtlasUse> usedBy;        // one per calling or using function, strongest first
		std::string error;
	};

	struct AtlasLimits
	{
		int children = 200;
		int codeLines = 400;
		int uses = 30;
		int contextLines = 2;   // lines shown above and below each use
	};

	// Reads one node for the Atlas reader from the index and the files: the tree loads a node only when
	// it is opened, so a repository of any size costs one small query per click.
	AtlasNode ReadAtlasNode(Database& database, const std::string& repositoryId, const std::filesystem::path& root,
		const std::string& kind, const std::string& name, double minConfidence, const AtlasLimits& limits = {});

	// For the bridge between the core and the UI, and later the MCP side.
	Json AtlasNodeToJson(const AtlasNode& node);
	AtlasNode AtlasNodeFromJson(const Json& json);
}
