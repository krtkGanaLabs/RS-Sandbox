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
	// The side panel: tabs of Atlas pages next to the chat. Each tab keeps its own back-and-forward history; links inside
	// a page move forward in their tab, while the chat and the Explorer open a tab (or show the one already open).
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
		// Opens a page in a tab: overview, module, file or symbol. The tab already showing it comes forward instead.
		void Open(const std::string& kind, const std::string& name);
		// A name from a sentence or the chat: a path opens the file, anything else the symbol.
		void OpenName(const std::string& name);
		bool Visible() const { return visible; }
		// Back and forward across the app: the page shown now ("kind:name", empty when none) and showing one again.
		std::string CurrentKey() { return tabs.empty() ? std::string() : Current(); }
		void OpenKey(const std::string& key) { OpenTab(key); }
		void Show() { visible = true; }
		void Hide() { visible = false; }

	private:
		static std::string Key(const std::string& kind, const std::string& name);
		const AtlasPage* Page(const std::string& key);   // asks the core the first time
		struct Tab
		{
			int id = 0;
			std::vector<std::string> history;   // pages opened in this tab, for back and forward
			std::size_t at = 0;
			int view = 0;                       // a function's callers, flowchart or impact
		};

		Tab* Active();
		std::string Current();
		void Navigate(const std::string& key);   // in the active tab
		void OpenTab(const std::string& key);
		static std::string KeyForName(const std::string& name);
		void DrawTabs(const RedSquirrelTheme& theme);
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
		std::vector<Tab> tabs;
		int activeTab = 0;                        // a Tab::id
		int nextTabId = 1;
		bool selectActive = false;                // the code chose the tab; tell the tab bar once
		bool visible = true;
		std::array<char, 256> find{};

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
