#include "RedSquirrelSolution.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <regex>
#include <set>
#include <sstream>
#include <system_error>

#include "RedSquirrelPaths.h"
#include "tinyxml2.h"

namespace redsquirrel
{
	namespace
	{
		constexpr const char* kSolutionFolderType = "2150E333-8FDC-42A3-9474-1A3956D46DE8";
		const std::set<std::string> kItemKinds = { "ClCompile", "ClInclude", "None", "Text", "CustomBuild", "ResourceCompile", "Image", "Natvis" };
		const std::set<std::string> kSkippedFolders = { "build", "out", "bin", "obj", "x64", "Debug", "Release", "node_modules" };

		std::string Upper(std::string text)
		{
			for (char& character : text)
				character = static_cast<char>(std::toupper(static_cast<unsigned char>(character)));
			return text;
		}

		std::string Lower(std::string text)
		{
			for (char& character : text)
				character = static_cast<char>(std::tolower(static_cast<unsigned char>(character)));
			return text;
		}

		// A path written in a solution or project file (Windows style, relative to that file's
		// folder), made repository-relative; empty when it leaves the repository.
		std::string Relative(const std::filesystem::path& root, const std::string& baseFolder, std::string written)
		{
			std::replace(written.begin(), written.end(), '\\', '/');
			std::string relPath = ToUtf8((FromUtf8(baseFolder) / FromUtf8(written)).lexically_normal());
			std::replace(relPath.begin(), relPath.end(), '\\', '/');
			if (relPath.empty() || relPath == "." || relPath == ".." || relPath.rfind("../", 0) == 0 || !InsideRoot(root, relPath))
				return {};
			return relPath;
		}

		std::string Folder(const std::string& relPath)
		{
			const std::size_t slash = relPath.rfind('/');
			return slash == std::string::npos ? std::string() : relPath.substr(0, slash);
		}

		std::string ReadText(const std::filesystem::path& file)
		{
			std::ifstream stream(file, std::ios::binary);
			std::ostringstream text;
			text << stream.rdbuf();
			std::string content = text.str();
			if (content.rfind("\xEF\xBB\xBF", 0) == 0)
				content.erase(0, 3);
			return content;
		}

		template <typename Visit>
		void ForEachElement(const tinyxml2::XMLElement* element, const Visit& visit)
		{
			for (; element != nullptr; element = element->NextSiblingElement())
			{
				visit(*element);
				ForEachElement(element->FirstChildElement(), visit);
			}
		}
	}

	std::vector<std::string> FindSolutions(const std::filesystem::path& root, int maxDepth)
	{
		std::vector<std::string> found;
		std::error_code error;
		for (auto entry = std::filesystem::recursive_directory_iterator(root, std::filesystem::directory_options::skip_permission_denied, error);
			 entry != std::filesystem::recursive_directory_iterator(); entry.increment(error))
		{
			if (error)
				break;
			const std::string name = ToUtf8(entry->path().filename());
			if (entry->is_directory(error))
			{
				if (name.empty() || name.front() == '.' || kSkippedFolders.count(name) || entry.depth() + 1 >= maxDepth)
					entry.disable_recursion_pending();
				continue;
			}
			if (name.size() > 4 && Lower(name.substr(name.size() - 4)) == ".sln")
			{
				std::string relPath = ToUtf8(entry->path().lexically_relative(root));
				std::replace(relPath.begin(), relPath.end(), '\\', '/');
				found.push_back(relPath);
			}
		}
		std::sort(found.begin(), found.end(), [](const std::string& left, const std::string& right) {
			const auto depthOf = [](const std::string& path) { return std::count(path.begin(), path.end(), '/'); };
			return depthOf(left) != depthOf(right) ? depthOf(left) < depthOf(right) : left < right;
		});
		return found;
	}

	Solution ReadSolution(const std::filesystem::path& root, const std::string& relPath)
	{
		static const std::regex projectLine(R"re(^Project\("\{([0-9A-Fa-f-]+)\}"\)\s*=\s*"([^"]*)",\s*"([^"]*)",\s*"\{([0-9A-Fa-f-]+)\}")re");
		static const std::regex nestedLine(R"(^\s*\{([0-9A-Fa-f-]+)\}\s*=\s*\{([0-9A-Fa-f-]+)\})");
		struct Entry
		{
			std::string name;
			std::string path;
			bool isFolder = false;
		};
		std::map<std::string, Entry> entries;
		std::vector<std::string> order;
		std::map<std::string, std::string> parents;
		bool inNested = false;

		std::istringstream lines(ReadText(root / FromUtf8(relPath)));
		for (std::string line; std::getline(lines, line);)
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			std::smatch match;
			if (std::regex_search(line, match, projectLine))
			{
				const std::string id = Upper(match[4]);
				entries[id] = { match[2], match[3], Upper(match[1]) == kSolutionFolderType };
				order.push_back(id);
				continue;
			}
			const std::size_t start = line.find_first_not_of(" \t");
			const std::string stripped = start == std::string::npos ? std::string() : line.substr(start);
			if (stripped.rfind("GlobalSection(NestedProjects)", 0) == 0)
				inNested = true;
			else if (stripped.rfind("EndGlobalSection", 0) == 0)
				inNested = false;
			else if (inNested && std::regex_search(line, match, nestedLine))
				parents[Upper(match[1])] = Upper(match[2]);
		}

		Solution solution;
		solution.relPath = relPath;
		solution.name = ToUtf8(FromUtf8(relPath).stem());
		const std::string baseFolder = Folder(relPath);
		for (const std::string& id : order)
		{
			const Entry& entry = entries[id];
			if (entry.isFolder || entry.path.size() < 8 || Lower(entry.path.substr(entry.path.size() - 8)) != ".vcxproj")
				continue;
			const std::string projectPath = Relative(root, baseFolder, entry.path);
			if (projectPath.empty())
				continue;
			std::vector<std::string> folders;   // innermost first
			for (auto parent = parents.find(id); parent != parents.end() && entries.count(parent->second) && folders.size() < 32;
				 parent = parents.find(parent->second))
				folders.push_back(entries[parent->second].name);
			std::string solutionFolder;
			for (auto folder = folders.rbegin(); folder != folders.rend(); ++folder)
				solutionFolder += (solutionFolder.empty() ? "" : "/") + *folder;
			solution.projects.push_back({ entry.name, projectPath, solutionFolder, {}, {} });
		}
		std::sort(solution.projects.begin(), solution.projects.end(), [](const SolutionProject& left, const SolutionProject& right) {
			const std::string leftFolder = Lower(left.solutionFolder), rightFolder = Lower(right.solutionFolder);
			return leftFolder != rightFolder ? leftFolder < rightFolder : Lower(left.name) < Lower(right.name);
		});
		return solution;
	}

	std::vector<SolutionFile> ReadProject(const std::filesystem::path& root, const std::string& relPath, std::string& error)
	{
		std::vector<SolutionFile> files;
		const std::string baseFolder = Folder(relPath);

		std::map<std::string, std::string> filters;   // lower-case Include -> filter
		const std::filesystem::path filtersFile = root / FromUtf8(relPath + ".filters");
		std::error_code exists;
		if (std::filesystem::is_regular_file(filtersFile, exists))
		{
			tinyxml2::XMLDocument document;
			if (document.Parse(ReadText(filtersFile).c_str()) == tinyxml2::XML_SUCCESS)
				ForEachElement(document.RootElement(), [&](const tinyxml2::XMLElement& element) {
					const char* include = element.Attribute("Include");
					const tinyxml2::XMLElement* filter = element.FirstChildElement("Filter");
					if (include != nullptr && kItemKinds.count(element.Name()) && filter != nullptr && filter->GetText() != nullptr)
					{
						std::string name = filter->GetText();
						std::replace(name.begin(), name.end(), '\\', '/');
						filters[Lower(include)] = name;
					}
				});
		}

		tinyxml2::XMLDocument document;
		if (document.Parse(ReadText(root / FromUtf8(relPath)).c_str()) != tinyxml2::XML_SUCCESS)
		{
			error = "Could not read the project file";
			return files;
		}
		std::set<std::string> seen;
		ForEachElement(document.RootElement(), [&](const tinyxml2::XMLElement& element) {
			const char* includeText = element.Attribute("Include");
			if (includeText == nullptr || !kItemKinds.count(element.Name()))
				return;
			const std::string include = includeText;
			if (include.find("$(") != std::string::npos || include.find('*') != std::string::npos)
				return;   // MSBuild properties and wildcards are not resolved
			const std::string filePath = Relative(root, baseFolder, include);
			if (filePath.empty() || !seen.insert(filePath).second)
				return;
			const auto filter = filters.find(Lower(include));
			files.push_back({ filePath, filter != filters.end() ? filter->second : std::string() });
		});
		return files;
	}

	std::vector<Solution> ReadSolutions(const std::filesystem::path& root)
	{
		std::vector<Solution> solutions;
		for (const std::string& relPath : FindSolutions(root))
		{
			Solution solution = ReadSolution(root, relPath);
			for (SolutionProject& project : solution.projects)
				project.files = ReadProject(root, project.relPath, project.error);
			solutions.push_back(std::move(solution));
		}
		return solutions;
	}
}
