#pragma once

#include <string>
#include <string_view>

namespace redsquirrel
{
	// How a file is shown: as code, as a Markdown page, as an rs-html page, as a picture, as structured data, as text.
	enum class FileViewer { Code, Markdown, Html, Picture, Data, Text, Binary };

	struct FileKind
	{
		std::string id;      // "cpp", "markdown", "html", "cmake", "json", "picture", ... (the side bar's icon and colour follow it)
		std::string name;    // "C++", "Markdown", "HTML", ...
		FileViewer viewer = FileViewer::Text;
	};

	// What a file is, the way VS Code tells: its whole name first (CMakeLists.txt, Makefile, .clang-format, LICENSE),
	// then its extension, then its first line (#!/usr/bin/env python, <?xml, <!DOCTYPE html>), and for a file with no
	// extension a look at its bytes (a zero byte means binary). `start` is the start of the file, when it is at hand.
	FileKind DetectFileKind(std::string_view fileName, std::string_view start = {});
}
