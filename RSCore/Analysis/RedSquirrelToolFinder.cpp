#include "RedSquirrelToolFinder.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <regex>
#include <sstream>

#include <nlohmann/json.hpp>

#include "RedSquirrelProcess.h"

namespace redsquirrel
{
	namespace
	{
		using Json = nlohmann::json;
		namespace fs = std::filesystem;

		std::vector<long long> VersionNumbers(const std::string& name)
		{
			std::vector<long long> numbers;
			std::stringstream stream(name);
			std::string part;
			while (std::getline(stream, part, '.'))
			{
				long long number = 0;
				for (const char letter : part)
				{
					if (std::isdigit(static_cast<unsigned char>(letter)) == 0)
						break;
					number = ((number * 10) + (letter - '0'));
				}
				numbers.push_back(number);
			}
			return numbers;
		}

		// Our own small environment read, so this file needs nothing from the model layer.
		std::string EnvironmentValue(const char* name)
		{
#ifdef _WIN32
			char* value = nullptr;
			std::size_t length = 0;
			if (_dupenv_s(&value, &length, name) != 0 || value == nullptr)
				return {};
			std::string text(value);
			std::free(value);
			return text;
#else
			const char* value = std::getenv(name);
			return (value == nullptr) ? std::string() : std::string(value);
#endif
		}

		std::string FirstMatch(const std::string& text, const std::string& pattern)
		{
			std::smatch match;
			if (std::regex_search(text, match, std::regex(pattern)))
				return match[1].str();
			return {};
		}

		bool FileExists(const std::string& path)
		{
			std::error_code error;
			return (!path.empty() && fs::is_regular_file(path, error));
		}

		std::string JoinPath(const std::string& base, const std::string& tail)
		{
			return (base + "/" + tail);
		}

		std::string ProbeOutput(const std::string& program, const std::vector<std::string>& arguments, const std::atomic<bool>* cancel)
		{
			try
			{
				const ProcessResult result = RunProcess(program, arguments, fs::path(), {}, std::chrono::seconds(10), {}, cancel);
				return (result.output + "\n" + result.errors);
			}
			catch (...)
			{
				return {};
			}
		}

		std::string WhyMissing(const std::string& id)
		{
			if (id == "msvc")
				return "Install Visual Studio's 'Desktop development with C++'";
			if (id == "clang-tidy")
				return "Add 'C++ Clang tools for Windows' in the Visual Studio Installer, or put clang-tidy on PATH";
			if (id == "cppcheck")
				return "Optional: install cppcheck yourself; RedSquirrel never ships it";
			if (id == "cmake")
				return "Install CMake (or Visual Studio's 'C++ CMake tools for Windows'), or put cmake on PATH";
			return "Install Ninja (or Visual Studio's 'C++ CMake tools for Windows'), or put ninja on PATH";
		}

		std::string ProbeVersion(const std::string& id, const std::string& path, const std::atomic<bool>* cancel)
		{
			if (id == "msvc")
				return ParseClVersion(ProbeOutput(path, {}, cancel));
			const std::string text = ProbeOutput(path, { "--version" }, cancel);
			if (id == "clang-tidy")
				return ParseClangTidyVersion(text);
			if (id == "cmake")
				return ParseCMakeVersion(text);
			if (id == "cppcheck")
				return ParseCppcheckVersion(text);
			return FirstMatch(text, "(\\d+\\.\\d+(?:\\.\\d+)*)");   // ninja prints just the number
		}

		// First existing candidate in REDSQUIRREL_TOOLS_DIR, then in PATH; empty when none.
		std::string SearchPath(const std::vector<std::string>& names)
		{
			std::string pathText = EnvironmentValue("PATH");
#ifdef _WIN32
			const char separator = ';';
			const std::vector<std::string> suffixes = { ".exe", ".bat", ".cmd", "" };
#else
			const char separator = ':';
			const std::vector<std::string> suffixes = { "" };
#endif
			// A team can pin its analyser versions in one folder that is searched first.
			const char* p = std::getenv("REDSQUIRREL_TOOLS_DIR");
			if (p != nullptr && *p != '\0')
				pathText = std::string(p) + separator + pathText;
			std::stringstream stream(pathText);
			std::string folder;
			while (std::getline(stream, folder, separator))
			{
				if (folder.empty())
					continue;
				for (const std::string& name : names)
				{
					for (const std::string& suffix : suffixes)
					{
						const std::string candidate = JoinPath(folder, name + suffix);
						if (FileExists(candidate))
							return candidate;
					}
				}
			}
			return {};
		}

		std::vector<std::string> NamesOf(const std::string& id)
		{
			if (id == "clang-tidy")
				return { "clang-tidy", "clang-tidy-19", "clang-tidy-18", "clang-tidy-17", "clang-tidy-16", "clang-tidy-15", "clang-tidy-14" };
			if (id == "msvc")
				return { "cl" };
			return { id };
		}

		std::vector<VsInstall> LocateVisualStudio(const std::atomic<bool>* cancel)
		{
#ifdef _WIN32
			std::string programFiles = EnvironmentValue("ProgramFiles(x86)");
			if (programFiles.empty())
				programFiles = "C:/Program Files (x86)";
			const std::string vswhere = JoinPath(programFiles, "Microsoft Visual Studio/Installer/vswhere.exe");
			if (!FileExists(vswhere))
				return {};
			const ProcessResult result = RunProcess(vswhere, { "-products", "*", "-requires", "Microsoft.VisualStudio.Component.VC.Tools.x86.x64",
				"-format", "json", "-utf8" }, fs::path(), {}, std::chrono::seconds(20), {}, cancel);
			return ParseVswhere(result.output);
#else
			(void)cancel;
			return {};
#endif
		}

		std::string LatestMsvcFolder(const std::string& vsInstall)
		{
			std::vector<std::string> names;
			std::error_code error;
			for (fs::directory_iterator it(JoinPath(vsInstall, "VC/Tools/MSVC"), error), end; !error && it != end; it.increment(error))
				names.push_back(it->path().filename().string());
			return LatestMsvcToolsVersion(names);
		}

		ToolInfo FindOne(const std::string& id, const std::map<std::string, std::string>& overrides, const std::vector<VsInstall>& installs,
			const std::atomic<bool>* cancel)
		{
			ToolInfo tool;
			tool.id = id;
			std::string path;
			const auto custom = overrides.find(id);
			if (custom != overrides.end() && FileExists(custom->second))
				path = custom->second;
			for (const VsInstall& install : installs)
			{
				if (!path.empty())
					break;
				std::string candidate;
				if (id == "msvc")
				{
					const std::string folder = LatestMsvcFolder(install.path);
					if (!folder.empty())
						candidate = MsvcClPath(ToolPaths{ install.path, folder });
				}
				else if (id == "clang-tidy")
					candidate = ClangTidyPathInVs(install.path);
				else if (id == "cmake")
					candidate = CMakePathInVs(install.path);
				else if (id == "ninja")
					candidate = NinjaPathInVs(install.path);
				if (FileExists(candidate))
				{
					path = candidate;
					if (id == "msvc" && FileExists(VcvarsPath(install.path)))
						tool.vcvars = VcvarsPath(install.path);
				}
			}
			if (path.empty())
				path = SearchPath(NamesOf(id));
			if (path.empty())
			{
				tool.why = WhyMissing(id);
				return tool;
			}
			tool.found = true;
			tool.path = path;
			tool.version = ProbeVersion(id, path, cancel);
			return tool;
		}
	}

	std::vector<VsInstall> ParseVswhere(const std::string& jsonText)
	{
		std::vector<VsInstall> installs;
		const Json root = Json::parse(jsonText, nullptr, false);
		if (!root.is_array())
			return installs;
		for (const Json& entry : root)
		{
			if (!entry.is_object())
				continue;
			VsInstall install;
			install.path = entry.value("installationPath", std::string());
			install.version = entry.value("installationVersion", std::string());
			install.displayName = entry.value("displayName", std::string());
			if (!install.path.empty())
				installs.push_back(install);
		}
		std::stable_sort(installs.begin(), installs.end(), [](const VsInstall& left, const VsInstall& right)
		{
			return (VersionNumbers(left.version) > VersionNumbers(right.version));
		});
		return installs;
	}

	std::string LatestMsvcToolsVersion(const std::vector<std::string>& folderNames)
	{
		std::string best;
		for (const std::string& name : folderNames)
		{
			if (name.empty() || std::isdigit(static_cast<unsigned char>(name.front())) == 0)
				continue;
			if (best.empty() || VersionNumbers(name) > VersionNumbers(best))
				best = name;
		}
		return best;
	}

	std::string MsvcClPath(const ToolPaths& paths)
	{
		return (paths.vsInstall + "/VC/Tools/MSVC/" + paths.msvcVersionFolder + "/bin/Hostx64/x64/cl.exe");
	}

	std::string ClangTidyPathInVs(const std::string& vsInstall)
	{
		return (vsInstall + "/VC/Tools/Llvm/x64/bin/clang-tidy.exe");
	}

	std::string CMakePathInVs(const std::string& vsInstall)
	{
		return (vsInstall + "/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe");
	}

	std::string NinjaPathInVs(const std::string& vsInstall)
	{
		return (vsInstall + "/Common7/IDE/CommonExtensions/Microsoft/CMake/Ninja/ninja.exe");
	}

	std::string VcvarsPath(const std::string& vsInstall)
	{
		return (vsInstall + "/VC/Auxiliary/Build/vcvars64.bat");
	}

	std::string ParseClVersion(const std::string& text)
	{
		return FirstMatch(text, "Compiler Version (\\d+\\.\\d+(?:\\.\\d+)*)");
	}

	std::string ParseClangTidyVersion(const std::string& text)
	{
		return FirstMatch(text, "LLVM version (\\d+\\.\\d+(?:\\.\\d+)*)");
	}

	std::string ParseCMakeVersion(const std::string& text)
	{
		return FirstMatch(text, "cmake version (\\d+\\.\\d+(?:\\.\\d+)*)");
	}

	std::string ParseCppcheckVersion(const std::string& text)
	{
		return FirstMatch(text, "Cppcheck (\\d+\\.\\d+(?:\\.\\d+)*)");
	}

	std::map<std::string, std::string> ParseSetOutput(const std::string& text)
	{
		std::map<std::string, std::string> variables;
		std::stringstream stream(text);
		std::string line;
		while (std::getline(stream, line))
		{
			if (!line.empty() && line.back() == '\r')
				line.pop_back();
			const std::size_t equals = line.find('=');
			if (equals == std::string::npos || equals == 0)
				continue;
			variables[line.substr(0, equals)] = line.substr(equals + 1);
		}
		return variables;
	}

	std::vector<std::string> EnvironmentDifference(const std::map<std::string, std::string>& before,
		const std::map<std::string, std::string>& after)
	{
		std::vector<std::string> changed;
		for (const auto& [name, value] : after)
		{
			const auto old = before.find(name);
			if (old == before.end() || old->second != value)
				changed.push_back(name);
		}
		return changed;
	}

	std::vector<ToolInfo> FindAnalysisTools(const std::map<std::string, std::string>& overrides, const std::atomic<bool>* cancel)
	{
		std::vector<ToolInfo> tools;
		try
		{
			const std::vector<VsInstall> installs = LocateVisualStudio(cancel);
			for (const std::string id : { "msvc", "clang-tidy", "cmake", "ninja", "cppcheck" })
			{
				if (cancel != nullptr && cancel->load())
					break;
				tools.push_back(FindOne(id, overrides, installs, cancel));
			}
		}
		catch (...)
		{
		}
		return tools;
	}
}
