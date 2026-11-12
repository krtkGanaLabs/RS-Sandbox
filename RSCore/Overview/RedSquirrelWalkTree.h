#pragma once

#include <cstddef>
#include <set>
#include <string>
#include <vector>

namespace redsquirrel
{
	// What the Walkthrough needs of one main part; the fields are those of the overview's part card.
	struct WalkPart
	{
		std::string name;     // the module, as the Atlas opens it
		std::string label;
		std::string meta;     // "595 files · library"
		std::string detail;   // the one-line description
		std::string extra;    // key classes, "A, B, C", the most called first
	};

	// A file of a part with its opening comment; the part's sub-folders are built from these.
	struct WalkFile
	{
		std::string relPath;  // from the repository root
		std::string detail;
	};

	struct WalkNode
	{
		std::string id;                       // "." for the repository, the module name, "module/sub" for a sub-folder
		std::string label;
		std::string role;                     // one word: library, program, tests, folder ...
		int files = 0;
		std::string description;
		std::vector<std::string> keySymbols;  // at most three, the most called first
		std::size_t parent = 0;               // index in WalkTree::nodes; the root is its own parent
		std::vector<std::size_t> children;    // in dependency order
		bool expandable = true;               // a part may get sub-folders when its page is read
	};

	struct WalkTree
	{
		std::vector<WalkNode> nodes;          // nodes[0] is the repository
		std::size_t Find(const std::string& id) const;   // nodes.size() when there is none
	};

	// A drawn row of the tree: the node, its depth (0 for the repository) and its row from the top.
	struct WalkRow
	{
		std::size_t node = 0;
		int depth = 0;
		int row = 0;
	};

	// The repository on top and the parts under it, in the order given (the overview's dependency order).
	WalkTree BuildWalkTree(const std::string& title, const std::vector<WalkPart>& parts);

	// Gives a part its sub-folders from its files (most-leaned-on first, as the module page lists them); files right in
	// the part form no node. Calling it again replaces the earlier children.
	void AddWalkFolders(WalkTree& tree, const std::string& partId, const std::vector<WalkFile>& files);

	// The rows to draw: pre-order, a node's children only when it is in opened.
	std::vector<WalkRow> LayoutWalk(const WalkTree& tree, const std::set<std::string>& opened);

	// Up to `most` nodes to read after this one: the following siblings in order, then those of its parent.
	std::vector<std::size_t> ReadNext(const WalkTree& tree, std::size_t node, std::size_t most = 3);
}
