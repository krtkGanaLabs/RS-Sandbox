#pragma once

#include <string>
#include <vector>

#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	// Tests › Integration › Processes: the APACE processes that exist (TestBench's catalog, from the process folder of
	// bench.json) and Draft tests, which writes one test per process as a draft suite a person approves before it runs.
	// Without a process folder it shows a small stand-in list and drafts into the preview only, so the page can be tried
	// on any PC. Nothing here creates, edits, starts or deletes a process.
	class GUI_RedSquirrelTestProcesses
	{
	public:
		void Draw(const RedSquirrelTheme& theme);

	private:
		struct Row
		{
			std::string name;
			std::string description;
			std::string file;
			int nodes = 0;
		};
		void Read();
		void Draft();

		bool read = false;
		bool standIn = false;
		std::string source;       // where the catalog came from
		std::vector<std::string> problems;
		std::vector<Row> rows;
		std::string notice;
		std::string preview;      // the drafted suite's text, in stand-in mode
		bool startApace = false;
	};
}
