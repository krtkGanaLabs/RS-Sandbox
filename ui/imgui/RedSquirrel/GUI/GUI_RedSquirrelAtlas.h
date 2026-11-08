#pragma once

#include <array>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "GUI_RedSquirrelChat.h"
#include "GUI_RedSquirrelGraphCanvas.h"
#include "RedSquirrelAtlasPage.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelExplainView.h"
#include "RedSquirrelGraphLayout.h"
#include "RedSquirrelTheme.h"

struct ImFont;

namespace redsquirrel
{
	// The Atlas: one page per question, for a person rather than a model. The overview says what the repository is
	// and how its parts depend on each other; a module lists its files; a file says who uses it and what it uses;
	// a class says where it sits in its family and what each derived class changes; a function shows its code,
	// what it can run and who calls it. The Explorer is the tree; the bar on top says where you are.
	class GUI_RedSquirrelAtlas
	{
	public:
		GUI_RedSquirrelAtlas(RedSquirrelBridge& bridge, GUI_RedSquirrelChat& chat);

		void SetRepository(const std::string& repoId);
		void Draw(const RedSquirrelTheme& theme);
		void OnEvent(const Event& event);
		void SetOpenFile(std::function<void(const std::string&, int)> open) { openFile = std::move(open); }
		void SetCodeFont(ImFont* font) { codeFont = font; }
		// A picture asked for elsewhere (the chat): call_flow, impact and class_tree open that symbol's page.
		void Explain(const std::string& kind, const std::string& target);
		// Opens a page: overview, module, file or symbol.
		void Open(const std::string& kind, const std::string& name);

	private:
		static std::string Key(const std::string& kind, const std::string& name);
		const AtlasPage* Page(const std::string& key);   // asks the core the first time
		void Navigate(const std::string& key);
		void Follow(const AtlasRow& row);

		void DrawBar(const RedSquirrelTheme& theme);
		void DrawPage(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawSentences(const RedSquirrelTheme& theme, const std::vector<std::string>& sentences, float width);
		void DrawRows(const RedSquirrelTheme& theme, const AtlasSection& section);
		void DrawSections(const RedSquirrelTheme& theme, const std::vector<const AtlasSection*>& sections);
		void DrawLayers(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawFamily(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawGrid(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawCode(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawUses(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawFlowchart(const RedSquirrelTheme& theme, const AtlasPage& page);
		void DrawImpact(const RedSquirrelTheme& theme, const AtlasPage& page);
		void PushCode() const;
		void PopCode() const;

		RedSquirrelBridge& bridge;
		GUI_RedSquirrelChat& chat;
		ImFont* codeFont = nullptr;
		std::string repoId;
		std::function<void(const std::string&, int)> openFile;

		std::map<std::string, AtlasPage> pages;   // by Key
		std::set<std::string> asked;
		std::vector<std::string> history;         // pages opened, for back and forward
		std::size_t historyAt = 0;
		std::array<char, 256> find{};
		int functionView = 0;                     // callers, flowchart, impact

		std::string flowFor;
		GraphFigure flowFigure;
		GraphView flowCanvas;
		int flowBranches = 0;
		int flowSteps = 0;

		bool explaining = false;
		std::string explainedFor;
		ExplainView explained;
		GraphFigure explainFigure;
		GraphView explainCanvas;
		std::string mermaid;
		std::string message;
	};
}
