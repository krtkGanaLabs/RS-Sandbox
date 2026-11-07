#include "RedSquirrelExplorerTree.h"

#include <algorithm>
#include <cctype>

namespace redsquirrel
{
	namespace
	{
		std::string Lower(std::string_view text)
		{
			std::string lower(text);
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
			return lower;
		}

		std::vector<std::string_view> Split(std::string_view path)
		{
			std::vector<std::string_view> parts;
			while (!path.empty())
			{
				const size_t slash = path.find('/');
				if (slash != 0)
					parts.push_back(path.substr(0, slash));
				path = slash == std::string_view::npos ? std::string_view() : path.substr(slash + 1);
			}
			return parts;
		}

		std::string_view FileName(std::string_view path)
		{
			const size_t slash = path.rfind('/');
			return (slash == std::string_view::npos ? path : path.substr(slash + 1));
		}

		// The child folder-like node with this label, created when missing.
		ExplorerNode& ChildFolder(ExplorerNode& parent, ExplorerNodeKind kind, std::string_view label)
		{
			for (ExplorerNode& child : parent.children)
				if (child.kind == kind && child.label == label)
					return child;
			ExplorerNode folder;
			folder.kind = kind;
			folder.label = std::string(label);
			folder.id = parent.id + "/" + std::string(label);
			parent.children.push_back(std::move(folder));
			return parent.children.back();
		}

		ExplorerNode& FolderPath(ExplorerNode& parent, ExplorerNodeKind kind, std::string_view path)
		{
			ExplorerNode* node = &parent;
			for (std::string_view part : Split(path))
				node = &ChildFolder(*node, kind, part);
			return *node;
		}

		void AddFile(ExplorerNode& parent, const std::string& relPath, bool indexed)
		{
			ExplorerNode file;
			file.kind = ExplorerNodeKind::File;
			file.label = std::string(FileName(relPath));
			file.relPath = relPath;
			file.id = parent.id + "/" + relPath;
			file.indexed = indexed;
			parent.children.push_back(std::move(file));
		}

		void Sort(ExplorerNode& node)
		{
			std::stable_sort(node.children.begin(), node.children.end(), [](const ExplorerNode& left, const ExplorerNode& right) {
				const bool leftFile = left.kind == ExplorerNodeKind::File;
				const bool rightFile = right.kind == ExplorerNodeKind::File;
				if (leftFile != rightFile)
					return rightFile;
				return Lower(left.label) < Lower(right.label);
			});
			for (ExplorerNode& child : node.children)
				Sort(child);
		}
	}

	ExplorerNode BuildSolutionTree(const std::vector<ExplorerSolutionInput>& solutions, const std::vector<std::string>& looseFiles)
	{
		ExplorerNode root;
		root.id = "solution";
		for (const ExplorerSolutionInput& input : solutions)
		{
			ExplorerNode& solution = ChildFolder(root, ExplorerNodeKind::Solution, input.name);
			solution.relPath = input.relPath;
			for (const ExplorerProjectInput& projectInput : input.projects)
			{
				ExplorerNode& folder = FolderPath(solution, ExplorerNodeKind::SolutionFolder, projectInput.solutionFolder);
				ExplorerNode& project = ChildFolder(folder, ExplorerNodeKind::Project, projectInput.name);
				project.relPath = projectInput.relPath;
				for (const ExplorerFileInput& file : projectInput.files)
					AddFile(FolderPath(project, ExplorerNodeKind::Filter, file.filter), file.relPath, file.indexed);
			}
		}
		if (!looseFiles.empty())
		{
			ExplorerNode& other = ChildFolder(root, ExplorerNodeKind::Folder, "Other files");
			for (const std::string& relPath : looseFiles)
			{
				const size_t slash = relPath.rfind('/');
				AddFile(FolderPath(other, ExplorerNodeKind::Folder, slash == std::string::npos ? "" : relPath.substr(0, slash)), relPath, true);
			}
		}
		Sort(root);
		return root;
	}

	ExplorerNode BuildFolderTree(const std::vector<std::string>& relPaths)
	{
		ExplorerNode root;
		root.id = "folders";
		for (const std::string& relPath : relPaths)
		{
			const size_t slash = relPath.rfind('/');
			AddFile(FolderPath(root, ExplorerNodeKind::Folder, slash == std::string::npos ? "" : relPath.substr(0, slash)), relPath, true);
		}
		Sort(root);
		return root;
	}

	ExplorerNode FilterTree(const ExplorerNode& node, std::string_view query)
	{
		const std::string wanted = Lower(query);
		ExplorerNode result = node;
		result.children.clear();
		for (const ExplorerNode& child : node.children)
		{
			if (child.kind == ExplorerNodeKind::File)
			{
				if (Lower(child.relPath).find(wanted) != std::string::npos)
					result.children.push_back(child);
				continue;
			}
			ExplorerNode kept = FilterTree(child, query);
			if (!kept.children.empty())
				result.children.push_back(std::move(kept));
		}
		return result;
	}

	size_t CountFiles(const ExplorerNode& node)
	{
		size_t count = node.kind == ExplorerNodeKind::File ? 1 : 0;
		for (const ExplorerNode& child : node.children)
			count += CountFiles(child);
		return count;
	}
}
