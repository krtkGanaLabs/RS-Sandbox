#include "RedSquirrelFileKinds.h"

#include <algorithm>
#include <cctype>
#include <map>

namespace redsquirrel
{
	namespace
	{
		std::string Lower(std::string_view text)
		{
			std::string lower(text);
			std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char character) { return static_cast<char>(std::tolower(character)); });
			return lower;
		}

		const FileKind kCpp{ "cpp", "C++", FileViewer::Code };
		const FileKind kC{ "c", "C", FileViewer::Code };
		const FileKind kMarkdown{ "markdown", "Markdown", FileViewer::Markdown };
		const FileKind kHtml{ "html", "HTML", FileViewer::Html };
		const FileKind kXml{ "xml", "XML", FileViewer::Data };
		const FileKind kJson{ "json", "JSON", FileViewer::Data };
		const FileKind kCmake{ "cmake", "CMake", FileViewer::Code };
		const FileKind kPython{ "python", "Python", FileViewer::Code };
		const FileKind kShell{ "shell", "Shell", FileViewer::Code };
		const FileKind kPicture{ "picture", "Picture", FileViewer::Picture };
		const FileKind kText{ "text", "Text", FileViewer::Text };
		const FileKind kBinary{ "binary", "Binary", FileViewer::Binary };
	}

	FileKind DetectFileKind(std::string_view fileName, std::string_view start)
	{
		const std::size_t slash = fileName.find_last_of("/\\");
		const std::string name = Lower(slash == std::string_view::npos ? fileName : fileName.substr(slash + 1));
		// 1. The whole name.
		static const std::map<std::string, FileKind> kNames = {
			{ "cmakelists.txt", kCmake }, { "makefile", { "make", "Makefile", FileViewer::Code } }, { "gnumakefile", { "make", "Makefile", FileViewer::Code } },
			{ ".clang-format", { "yaml", "clang-format", FileViewer::Data } }, { ".clang-tidy", { "yaml", "clang-tidy", FileViewer::Data } },
			{ ".gitignore", { "git", "Git ignore", FileViewer::Text } }, { ".gitattributes", { "git", "Git attributes", FileViewer::Text } },
			{ ".gitmodules", { "git", "Git modules", FileViewer::Text } }, { ".editorconfig", { "ini", "EditorConfig", FileViewer::Data } },
			{ "license", { "license", "Licence", FileViewer::Text } }, { "licence", { "license", "Licence", FileViewer::Text } },
			{ "dockerfile", { "docker", "Dockerfile", FileViewer::Code } },
		};
		if (const auto known = kNames.find(name); known != kNames.end())
			return known->second;
		// 2. The extension.
		static const std::map<std::string, FileKind> kExtensions = {
			{ "cpp", kCpp }, { "cc", kCpp }, { "cxx", kCpp }, { "c++", kCpp }, { "hpp", kCpp }, { "hh", kCpp }, { "hxx", kCpp }, { "h++", kCpp },
			{ "inl", kCpp }, { "ipp", kCpp }, { "tpp", kCpp }, { "ixx", kCpp }, { "cppm", kCpp }, { "h", kCpp }, { "c", kC },
			{ "m", { "objc", "Objective-C", FileViewer::Code } }, { "mm", { "objcpp", "Objective-C++", FileViewer::Code } },
			{ "cu", { "cuda", "CUDA", FileViewer::Code } }, { "cuh", { "cuda", "CUDA", FileViewer::Code } },
			{ "metal", { "metal", "Metal", FileViewer::Code } }, { "glsl", { "shader", "GLSL", FileViewer::Code } }, { "comp", { "shader", "GLSL", FileViewer::Code } },
			{ "hlsl", { "shader", "HLSL", FileViewer::Code } }, { "cs", { "csharp", "C#", FileViewer::Code } }, { "java", { "java", "Java", FileViewer::Code } },
			{ "py", kPython }, { "pyi", kPython }, { "js", { "javascript", "JavaScript", FileViewer::Code } }, { "mjs", { "javascript", "JavaScript", FileViewer::Code } },
			{ "ts", { "typescript", "TypeScript", FileViewer::Code } }, { "rs", { "rust", "Rust", FileViewer::Code } }, { "go", { "go", "Go", FileViewer::Code } },
			{ "swift", { "swift", "Swift", FileViewer::Code } }, { "kt", { "kotlin", "Kotlin", FileViewer::Code } },
			{ "sh", kShell }, { "bash", kShell }, { "zsh", kShell }, { "ps1", { "powershell", "PowerShell", FileViewer::Code } },
			{ "bat", { "batch", "Batch", FileViewer::Code } }, { "cmd", { "batch", "Batch", FileViewer::Code } }, { "cmake", kCmake },
			{ "md", kMarkdown }, { "markdown", kMarkdown }, { "mdx", kMarkdown }, { "html", kHtml }, { "htm", kHtml }, { "xhtml", kHtml },
			{ "css", { "css", "CSS", FileViewer::Code } }, { "xml", kXml }, { "xsd", kXml }, { "xsl", kXml }, { "svg", { "svg", "SVG", FileViewer::Data } },
			{ "vcxproj", kXml }, { "props", kXml }, { "targets", kXml }, { "filters", kXml }, { "resx", kXml }, { "sln", { "solution", "Solution", FileViewer::Text } },
			{ "json", kJson }, { "jsonc", kJson }, { "yml", { "yaml", "YAML", FileViewer::Data } }, { "yaml", { "yaml", "YAML", FileViewer::Data } },
			{ "toml", { "toml", "TOML", FileViewer::Data } }, { "ini", { "ini", "INI", FileViewer::Data } }, { "cfg", { "ini", "Config", FileViewer::Data } },
			{ "txt", kText }, { "log", { "log", "Log", FileViewer::Text } }, { "csv", { "csv", "CSV", FileViewer::Data } },
			{ "png", kPicture }, { "jpg", kPicture }, { "jpeg", kPicture }, { "gif", kPicture }, { "bmp", kPicture }, { "ico", kPicture }, { "webp", kPicture },
			{ "ttf", { "font", "Font", FileViewer::Binary } }, { "otf", { "font", "Font", FileViewer::Binary } }, { "exe", kBinary }, { "dll", kBinary },
			{ "lib", kBinary }, { "obj", kBinary }, { "a", kBinary }, { "so", kBinary }, { "zip", { "archive", "Archive", FileViewer::Binary } },
			{ "pdf", { "pdf", "PDF", FileViewer::Binary } }, { "rc", { "resource", "Resource script", FileViewer::Code } },
		};
		const std::size_t dot = name.rfind('.');
		if (dot != std::string::npos && dot + 1 < name.size())
			if (const auto known = kExtensions.find(name.substr(dot + 1)); known != kExtensions.end())
				return known->second;
		// 3. The first line.
		const std::string first = Lower(start.substr(0, start.find('\n')));
		if (first.rfind("#!", 0) == 0)
			return first.find("python") != std::string::npos ? kPython : kShell;
		if (first.rfind("<?xml", 0) == 0)
			return kXml;
		if (first.rfind("<!doctype html", 0) == 0 || first.rfind("<html", 0) == 0)
			return kHtml;
		// 4. The bytes: a zero byte means binary.
		if (start.find('\0') != std::string_view::npos)
			return kBinary;
		return kText;
	}
}
