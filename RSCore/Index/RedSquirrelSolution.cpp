#include "RedSquirrelSolution.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <optional>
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

		// The items of a project file and of the property sheets it imports, the way Visual Studio lists
		// them: $(Name) properties defined in those files are expanded, with $(ProjectDir) and
		// $(MSBuildThisFileDirectory) known. APACE keeps its own sources in an imported .props file this way.
		// Values are kept relative to the project's folder, which is what MSBuild resolves item paths against.
		class ProjectItems
		{
		public:
			ProjectItems(const std::filesystem::path& root, const std::string& projectPath)
				: root(root), projectFolder(Folder(projectPath))
			{
			}

			// Visits each item as (element, include) with the include expanded and relative to the project folder.
			template <typename Visit>
			bool Read(const std::string& relPath, const Visit& visit, int depth = 0)
			{
				tinyxml2::XMLDocument document;
				if (document.Parse(ReadText(root / FromUtf8(relPath)).c_str()) != tinyxml2::XML_SUCCESS || document.RootElement() == nullptr)
					return false;
				const std::string fileFolder = FromProject(Folder(relPath));
				for (const tinyxml2::XMLElement* group = document.RootElement()->FirstChildElement(); group != nullptr; group = group->NextSiblingElement())
				{
					const std::string kind = group->Name();
					if (kind == "PropertyGroup")
						for (const tinyxml2::XMLElement* property = group->FirstChildElement(); property != nullptr; property = property->NextSiblingElement())
							Define(*property, fileFolder);
					else if (kind == "Import" || kind == "ImportGroup")
						for (const tinyxml2::XMLElement* import = kind == "Import" ? group : group->FirstChildElement("Import"); import != nullptr;
							 import = kind == "Import" ? nullptr : import->NextSiblingElement("Import"))
							Import(*import, relPath, fileFolder, visit, depth);
					else if (kind == "ItemGroup")
						for (const tinyxml2::XMLElement* item = group->FirstChildElement(); item != nullptr; item = item->NextSiblingElement())
						{
							const char* include = item->Attribute("Include");
							if (include == nullptr || !kItemKinds.count(item->Name()))
								continue;
							const std::optional<std::string> expanded = Expand(include, fileFolder);
							if (expanded && expanded->find('*') == std::string::npos)
								visit(*item, *expanded);   // properties it cannot know and wildcards are left out
						}
				}
				return true;
			}

		private:
			// A folder of the repository, written relative to the project's folder, ending in a slash.
			std::string FromProject(const std::string& folder) const
			{
				std::string relative = ToUtf8((root / FromUtf8(folder)).lexically_normal().lexically_relative((root / FromUtf8(projectFolder)).lexically_normal()));
				std::replace(relative.begin(), relative.end(), '\\', '/');
				return (relative.empty() || relative == ".") ? std::string() : relative + "/";
			}

			std::optional<std::string> Expand(const std::string& text, const std::string& fileFolder, int depth = 0) const
			{
				std::string result;
				std::size_t at = 0;
				while (at < text.size())
				{
					const std::size_t open = text.find("$(", at);
					if (open == std::string::npos)
					{
						result += text.substr(at);
						break;
					}
					const std::size_t close = text.find(')', open);
					if (close == std::string::npos)
						return std::nullopt;
					result += text.substr(at, open - at);
					const std::string name = text.substr(open + 2, close - open - 2);
					if (name == "ProjectDir" || name == "MSBuildProjectDirectory")
						result += name == "ProjectDir" ? std::string() : ".";
					else if (name == "MSBuildThisFileDirectory")
						result += fileFolder;
					else if (const auto known = properties.find(name); known != properties.end() && depth < 8)
						result += known->second;
					else
						return std::nullopt;   // an environment value, a property function, a Visual Studio setting
					at = close + 1;
				}
				return result;
			}

			void Define(const tinyxml2::XMLElement& property, const std::string& fileFolder)
			{
				const std::string name = property.Name();
				const bool conditional = property.Attribute("Condition") != nullptr;
				if (conditional && properties.count(name))
					return;   // a conditional value only fills a gap; the configuration is not evaluated
				const std::optional<std::string> value = Expand(property.GetText() != nullptr ? property.GetText() : "", fileFolder);
				if (value)
					properties[name] = *value;
			}

			template <typename Visit>
			void Import(const tinyxml2::XMLElement& import, const std::string& importingPath, const std::string& fileFolder, const Visit& visit, int depth)
			{
				const char* project = import.Attribute("Project");
				if (project == nullptr || depth >= 4)
					return;
				const std::string written = project;
				const std::optional<std::string> expanded = Expand(written, fileFolder);
				if (!expanded)
					return;
				// Without properties a path is relative to the importing file; expanded ones are relative to the project.
				const std::string importedPath = Relative(root, written.find("$(") == std::string::npos ? Folder(importingPath) : projectFolder, *expanded);
				std::error_code exists;
				if (importedPath.empty() || !imported.insert(importedPath).second || !std::filesystem::is_regular_file(root / FromUtf8(importedPath), exists))
					return;
				Read(importedPath, visit, depth + 1);
			}

			const std::filesystem::path& root;
			const std::string projectFolder;
			std::map<std::string, std::string> properties;
			std::set<std::string> imported;
		};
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

		std::set<std::string> seen;
		ProjectItems items(root, relPath);
		const bool read = items.Read(relPath, [&](const tinyxml2::XMLElement&, const std::string& include) {
			const std::string filePath = Relative(root, baseFolder, include);
			if (filePath.empty() || !seen.insert(filePath).second)
				return;
			const auto filter = filters.find(Lower(include));
			files.push_back({ filePath, filter != filters.end() ? filter->second : std::string() });
		});
		if (!read)
			error = "Could not read the project file";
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
