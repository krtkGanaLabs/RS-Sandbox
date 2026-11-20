#pragma once

#include <string>
#include <string_view>
#include <vector>

namespace redsquirrel
{
	enum class ExplorerNodeKind { Root, Solution, SolutionFolder, Project, Filter, Folder, File };

	struct ExplorerNode
	{
		ExplorerNodeKind kind = ExplorerNodeKind::Root;
		std::string label;
		std::string relPath;     // files and projects
		std::string id;          // stable key for remembering what is expanded
		bool indexed = true;
		size_t fileCount = 0;    // files at and below this node (set by the builders and FilterTree)
		std::vector<ExplorerNode> children;
	};

	struct ExplorerFileInput
	{
		std::string relPath;
		std::string filter;      // "Source Files/Motion"; empty for the project root
		bool indexed = true;
	};

	struct ExplorerProjectInput
	{
		std::string name;
		std::string relPath;
		std::string solutionFolder;   // "Plugins/Cameras"; empty at the solution root
		std::vector<ExplorerFileInput> files;
	};

	struct ExplorerSolutionInput
	{
		std::string name;
		std::string relPath;
		std::vector<ExplorerProjectInput> projects;
	};

	// Solution > solution folders > projects > filters > files, plus "Other files" for
	// indexed files no project lists. Folders come before files; names sort without case.
	ExplorerNode BuildSolutionTree(const std::vector<ExplorerSolutionInput>& solutions, const std::vector<std::string>& looseFiles);

	// The repository as plain folders.
	ExplorerNode BuildFolderTree(const std::vector<std::string>& relPaths);

	// Only files whose path contains `query` (ignoring case), with the nodes above them.
	ExplorerNode FilterTree(const ExplorerNode& root, std::string_view query);

	size_t CountFiles(const ExplorerNode& node);
}
