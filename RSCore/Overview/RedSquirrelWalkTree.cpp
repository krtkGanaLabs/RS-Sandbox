#include "RedSquirrelWalkTree.h"

#include <algorithm>
#include <cstdlib>
#include <map>
#include <sstream>

namespace redsquirrel
{
	namespace
	{
		std::string Trimmed(const std::string& text)
		{
			const std::size_t first = text.find_first_not_of(" \t");
			if (first == std::string::npos)
				return std::string();
			return text.substr(first, text.find_last_not_of(" \t") - first + 1);
		}

		// "595 files · library" -> 595 and "library".
		void ReadMeta(const std::string& meta, int& files, std::string& role)
		{
			files = std::atoi(meta.c_str());
			const std::size_t dot = meta.find("\xC2\xB7");
			role = dot == std::string::npos ? std::string() : Trimmed(meta.substr(dot + 2));
		}

		std::vector<std::string> Symbols(const std::string& text)
		{
			std::vector<std::string> names;
			std::stringstream stream(text);
			std::string name;
			while (names.size() < 3 && std::getline(stream, name, ','))
				if (!(name = Trimmed(name)).empty())
					names.push_back(name);
			return names;
		}

		void Remove(WalkTree& tree, std::size_t index)
		{
			// Only leaves are ever removed (sub-folders have no children), so the indexes above shift by one.
			// The parent forgets the leaf first, or a caller emptying a parent's children would never finish.
			std::vector<std::size_t>& siblings = tree.nodes[tree.nodes[index].parent].children;
			siblings.erase(std::remove(siblings.begin(), siblings.end(), index), siblings.end());
			tree.nodes.erase(tree.nodes.begin() + static_cast<std::ptrdiff_t>(index));
			for (WalkNode& node : tree.nodes)
			{
				if (node.parent > index)
					--node.parent;
				for (std::size_t& child : node.children)
					if (child > index)
						--child;
			}
		}
	}

	std::size_t WalkTree::Find(const std::string& id) const
	{
		for (std::size_t index = 0; index < nodes.size(); ++index)
			if (nodes[index].id == id)
				return index;
		return nodes.size();
	}

	WalkTree BuildWalkTree(const std::string& title, const std::vector<WalkPart>& parts)
	{
		WalkTree tree;
		WalkNode root;
		root.id = ".";
		root.label = title.empty() ? std::string("Repository") : title;
		root.role = "repository";
		root.description = "The whole repository; open a part to see what it is made of.";
		tree.nodes.push_back(root);
		for (const WalkPart& part : parts)
		{
			WalkNode node;
			node.id = part.name;
			node.label = part.label.empty() ? part.name : part.label;
			ReadMeta(part.meta, node.files, node.role);
			node.description = part.detail;
			node.keySymbols = Symbols(part.extra);
			node.parent = 0;
			tree.nodes[0].children.push_back(tree.nodes.size());
			tree.nodes.push_back(node);
			tree.nodes[0].files += node.files;
		}
		return tree;
	}

	void AddWalkFolders(WalkTree& tree, const std::string& partId, const std::vector<WalkFile>& files)
	{
		std::size_t part = tree.Find(partId);
		if (part >= tree.nodes.size() || part == 0)
			return;
		while (!tree.nodes[part].children.empty())
		{
			Remove(tree, tree.nodes[part].children.back());
			part = tree.Find(partId);
		}
		const std::string prefix = partId == "." ? std::string() : partId + "/";
		std::vector<std::string> order;
		std::map<std::string, WalkNode> folders;
		for (const WalkFile& file : files)
		{
			if (file.relPath.compare(0, prefix.size(), prefix) != 0)
				continue;
			const std::string below = file.relPath.substr(prefix.size());
			const std::size_t slash = below.find('/');
			if (slash == std::string::npos)
				continue;
			const std::string name = below.substr(0, slash);
			auto found = folders.find(name);
			if (found == folders.end())
			{
				WalkNode node;
				node.id = prefix + name;
				node.label = name;
				node.role = name == "tests" || name == "test" ? "tests" : "folder";
				node.expandable = false;
				found = folders.emplace(name, node).first;
				order.push_back(name);
			}
			++found->second.files;
			if (found->second.description.empty())
				found->second.description = file.detail;
		}
		for (const std::string& name : order)
		{
			WalkNode node = folders[name];
			node.parent = part;
			tree.nodes[part].children.push_back(tree.nodes.size());
			tree.nodes.push_back(node);
		}
	}

	std::vector<WalkRow> LayoutWalk(const WalkTree& tree, const std::set<std::string>& opened)
	{
		std::vector<WalkRow> rows;
		if (tree.nodes.empty())
			return rows;
		// Pre-order with an explicit stack: a deep repository must not cost stack.
		std::vector<std::pair<std::size_t, int>> pending{ { 0, 0 } };
		while (!pending.empty())
		{
			const auto [index, depth] = pending.back();
			pending.pop_back();
			rows.push_back({ index, depth, static_cast<int>(rows.size()) });
			const WalkNode& node = tree.nodes[index];
			if (index == 0 || opened.count(node.id) > 0)
				for (auto child = node.children.rbegin(); child != node.children.rend(); ++child)
					pending.emplace_back(*child, depth + 1);
		}
		return rows;
	}

	std::vector<std::size_t> ReadNext(const WalkTree& tree, std::size_t node, std::size_t most)
	{
		std::vector<std::size_t> next;
		if (node >= tree.nodes.size())
			return next;
		if (node == 0)
		{
			for (std::size_t child : tree.nodes[0].children)
				if (next.size() < most)
					next.push_back(child);
			return next;
		}
		// The following siblings, then the following parts when this is a sub-folder.
		for (std::size_t level = node; level != 0 && next.size() < most; level = tree.nodes[level].parent)
		{
			const std::vector<std::size_t>& siblings = tree.nodes[tree.nodes[level].parent].children;
			const auto at = std::find(siblings.begin(), siblings.end(), level);
			for (auto sibling = at == siblings.end() ? at : at + 1; sibling != siblings.end() && next.size() < most; ++sibling)
				next.push_back(*sibling);
		}
		return next;
	}
}
