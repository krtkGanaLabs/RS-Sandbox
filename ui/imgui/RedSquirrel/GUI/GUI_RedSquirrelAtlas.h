#pragma once

#include <string>
#include <vector>

#include "GUI_RedSquirrelChat.h"
#include "GUI_RedSquirrelGraphCanvas.h"
#include "RedSquirrelBridge.h"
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

	private:
		void Load(const Json& atlas);
		void DrawList(const char* id, const std::vector<AtlasEntry>& entries, const char* countLabel);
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
	};
}
