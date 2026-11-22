#include "RedSquirrelExplorerTree.h"

#include <algorithm>
#include <cctype>
#include <memory>
#include <unordered_map>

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

		// The tree while it is built: every folder finds its child by label in a hash map, so a folder with
		// 100k sibling folders is not scanned once per file. Converted into ExplorerNode (sorted) at the end.
		struct Scratch
		{
			ExplorerNode node;   // children stay empty here
			std::string lowerLabel;
			std::vector<std::unique_ptr<Scratch>> kids;
			std::unordered_map<std::string, Scratch*> folderByKey;   // kind + label of the folder-like kids
		};

		Scratch& ChildFolder(Scratch& parent, ExplorerNodeKind kind, std::string_view label)
		{
			std::string key(1, static_cast<char>('0' + static_cast<int>(kind)));
			key.append(label);
			const auto found = parent.folderByKey.find(key);
			if (found != parent.folderByKey.end())
				return *found->second;
			auto folder = std::make_unique<Scratch>();
			folder->node.kind = kind;
			folder->node.label = std::string(label);
			folder->node.id = parent.node.id + "/" + std::string(label);
			folder->lowerLabel = Lower(label);
			Scratch& added = *folder;
			parent.folderByKey.emplace(std::move(key), &added);
			parent.kids.push_back(std::move(folder));
			return added;
		}

		Scratch& FolderPath(Scratch& parent, ExplorerNodeKind kind, std::string_view path)
		{
			Scratch* node = &parent;
			for (std::string_view part : Split(path))
				node = &ChildFolder(*node, kind, part);
			return *node;
		}

		void AddFile(Scratch& parent, const std::string& relPath, bool indexed)
		{
			auto file = std::make_unique<Scratch>();
			file->node.kind = ExplorerNodeKind::File;
			file->node.label = std::string(FileName(relPath));
			file->node.relPath = relPath;
			file->node.id = parent.node.id + "/" + relPath;
			file->node.indexed = indexed;
			file->lowerLabel = Lower(file->node.label);
			parent.kids.push_back(std::move(file));
		}

		// Folders before files, names without case; equal names keep the order they were added in.
		ExplorerNode Finish(Scratch& scratch)
		{
			ExplorerNode result = std::move(scratch.node);
			std::stable_sort(scratch.kids.begin(), scratch.kids.end(), [](const std::unique_ptr<Scratch>& left, const std::unique_ptr<Scratch>& right)
			{
				const bool leftFile = left->node.kind == ExplorerNodeKind::File;
				const bool rightFile = right->node.kind == ExplorerNodeKind::File;
				if (leftFile != rightFile)
					return rightFile;
				return (left->lowerLabel < right->lowerLabel);
			});
			result.children.reserve(scratch.kids.size());
			result.fileCount = (result.kind == ExplorerNodeKind::File ? 1 : 0);
			for (std::unique_ptr<Scratch>& kid : scratch.kids)
			{
				result.children.push_back(Finish(*kid));
				result.fileCount += result.children.back().fileCount;
			}
			return result;
		}
	}

	ExplorerNode BuildSolutionTree(const std::vector<ExplorerSolutionInput>& solutions, const std::vector<std::string>& looseFiles)
	{
		Scratch root;
		root.node.id = "solution";
		for (const ExplorerSolutionInput& input : solutions)
		{
			Scratch& solution = ChildFolder(root, ExplorerNodeKind::Solution, input.name);
			solution.node.relPath = input.relPath;
			for (const ExplorerProjectInput& projectInput : input.projects)
			{
				Scratch& folder = FolderPath(solution, ExplorerNodeKind::SolutionFolder, projectInput.solutionFolder);
				Scratch& project = ChildFolder(folder, ExplorerNodeKind::Project, projectInput.name);
				project.node.relPath = projectInput.relPath;
				for (const ExplorerFileInput& file : projectInput.files)
					AddFile(FolderPath(project, ExplorerNodeKind::Filter, file.filter), file.relPath, file.indexed);
			}
		}
		if (!looseFiles.empty())
		{
			Scratch& other = ChildFolder(root, ExplorerNodeKind::Folder, "Other files");
			for (const std::string& relPath : looseFiles)
			{
				const size_t slash = relPath.rfind('/');
				AddFile(FolderPath(other, ExplorerNodeKind::Folder, slash == std::string::npos ? "" : relPath.substr(0, slash)), relPath, true);
			}
		}
		return Finish(root);
	}

	ExplorerNode BuildFolderTree(const std::vector<std::string>& relPaths)
	{
		Scratch root;
		root.node.id = "folders";
		for (const std::string& relPath : relPaths)
		{
			const size_t slash = relPath.rfind('/');
			AddFile(FolderPath(root, ExplorerNodeKind::Folder, slash == std::string::npos ? "" : relPath.substr(0, slash)), relPath, true);
		}
		return Finish(root);
	}

	ExplorerNode FilterTree(const ExplorerNode& node, std::string_view query)
	{
		const std::string wanted = Lower(query);
		// The node itself without its children: copying the whole node and clearing it afterwards copied every subtree once
		// per level, which made a search in a big repository slow.
		ExplorerNode result;
		result.kind = node.kind;
		result.label = node.label;
		result.relPath = node.relPath;
		result.id = node.id;
		result.indexed = node.indexed;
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
		result.fileCount = 0;
		for (const ExplorerNode& kept : result.children)
			result.fileCount += kept.fileCount;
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
