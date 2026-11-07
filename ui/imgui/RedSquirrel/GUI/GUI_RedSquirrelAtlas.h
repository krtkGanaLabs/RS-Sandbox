#pragma once

#include <array>
#include <functional>
#include <string>
#include <vector>

#include "GUI_RedSquirrelChat.h"
#include "GUI_RedSquirrelGraphCanvas.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelExplainView.h"
#include "RedSquirrelGraphLayout.h"
#include "RedSquirrelTheme.h"

namespace redsquirrel
{
	struct AtlasEntry
	{
		std::string name;
		std::string relPath;
		int line = 0;
		int count = 0;
	};

	// The repository atlas: module map plus the places worth knowing, built by the core
	// from the index alone. The arrangement is the person's and is kept per repository.
	class GUI_RedSquirrelAtlas
	{
	public:
		GUI_RedSquirrelAtlas(RedSquirrelBridge& bridge, GUI_RedSquirrelChat& chat);

		void SetRepository(const std::string& repoId);
		void Draw(const RedSquirrelTheme& theme);
		void OnEvent(const Event& event);
		// Where a clicked node or row opens its code.
		void SetOpenFile(std::function<void(const std::string&, int)> open) { openFile = std::move(open); }
		// Shows a picture of the code: "call_flow", "impact", "class_tree", "include_cycles", "file_impact".
		void Explain(const std::string& kind, const std::string& target);

	private:
		void Load(const Json& atlas);
		void DrawList(const char* id, const std::vector<AtlasEntry>& entries, const char* countLabel, const char* explainKind);
		void DrawExplainControls();
		void DrawExplained(const RedSquirrelTheme& theme);
		// Writes the picture as a page; sharing puts it in the share folder and opens that folder instead.
		void OpenInBrowser(const RedSquirrelTheme& theme, bool sharing);
		std::string LayoutPath() const;
		void SaveLayoutFile() const;

		RedSquirrelBridge& bridge;
		GUI_RedSquirrelChat& chat;
		std::string repoId;
		GraphFigure modules;
		GraphView view;
		std::vector<AtlasEntry> mostCalled;
		std::vector<AtlasEntry> mostCalling;
		std::vector<AtlasEntry> hierarchies;
		std::vector<AtlasEntry> entryPoints;
		std::string message;
		bool loaded = false;

		int pictureKind = 0;                 // 0 is the module map; else an index into kExplainKinds
		std::array<char, 256> target{};
		int depth = 3;
		bool explaining = false;             // a request is out
		ExplainView explained;               // what the last answer showed
		std::string mermaid;
		GraphFigure explainFigure;
		GraphView explainCanvas;
		std::function<void(const std::string&, int)> openFile;
	};
}
