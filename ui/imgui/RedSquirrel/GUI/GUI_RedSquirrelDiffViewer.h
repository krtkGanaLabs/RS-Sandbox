#pragma once

#include <string>
#include <vector>

#include "RedSquirrelDiffModel.h"
#include "RedSquirrelTheme.h"
#include "imgui.h"

namespace redsquirrel
{
	// A proposal's diff at full size, unified or side by side. Decisions stay in the chat card.
	class GUI_RedSquirrelDiffViewer
	{
	public:
		void Show(std::string title, std::vector<DiffFile> files);
		void Draw(const RedSquirrelTheme& theme);
		void SetCodeFont(ImFont* font) { codeFont = font; }

	private:
		std::string title;
		std::vector<DiffFile> files;
		size_t selectedFile = 0;
		bool sideBySide = true;
		bool focusWindow = false;
		ImFont* codeFont = nullptr;
	};

	struct TraceStepRow
	{
		std::string kind;     // node, tool, llm
		std::string name;
		std::string input;
		std::string output;
		std::string error;
		int durationMs = 0;
	};

	// What one run did, step by step, from its saved trace.
	class GUI_RedSquirrelTracePanel
	{
	public:
		void Show(const std::string& traceId);
		void Load(const std::string& traceId, bool ok, const std::string& error, const std::vector<TraceStepRow>& steps,
			std::string summary);
		const std::string& Wanted() const { return traceId; }
		void Draw(const RedSquirrelTheme& theme);

	private:
		std::string traceId;
		std::string summary;
		std::string error;
		std::vector<TraceStepRow> steps;
		bool loading = false;
		bool focusWindow = false;
	};
}
