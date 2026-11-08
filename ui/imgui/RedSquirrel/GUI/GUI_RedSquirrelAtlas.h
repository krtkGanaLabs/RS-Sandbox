#pragma once

#include <array>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "GUI_RedSquirrelChat.h"
#include "GUI_RedSquirrelGraphCanvas.h"
#include "RedSquirrelAtlasTree.h"
#include "RedSquirrelBridge.h"
#include "RedSquirrelExplainView.h"
#include "RedSquirrelFunctionFlow.h"
#include "RedSquirrelGraphLayout.h"
#include "RedSquirrelSequence.h"
#include "RedSquirrelTheme.h"

struct ImFont;

namespace redsquirrel
{
	struct AtlasEntry
	{
		std::string name;
		std::string relPath;
		int line = 0;
		int count = 0;
	};

	// The Atlas: a tree of the code (repository, modules, classes, functions, members) beside a reader with
	// the open node's code, the call sites that use it and a picture of it. Nodes load when opened, so the
	// repository's size does not matter. The repository's own page keeps the module map and the lists.
	class GUI_RedSquirrelAtlas
	{
	public:
		GUI_RedSquirrelAtlas(RedSquirrelBridge& bridge, GUI_RedSquirrelChat& chat);

		void SetRepository(const std::string& repoId);
		void Draw(const RedSquirrelTheme& theme);
		void OnEvent(const Event& event);
		// Where a clicked node or row opens its code.
		void SetOpenFile(std::function<void(const std::string&, int)> open) { openFile = std::move(open); }
		void SetCodeFont(ImFont* font) { codeFont = font; }
		// Shows a picture of the code: "call_flow", "impact", "class_tree", "include_cycles", "file_impact".
		void Explain(const std::string& kind, const std::string& target);
		// Opens a node in the reader: kind is repository, module or symbol (a class, function or member).
		void Open(const std::string& kind, const std::string& name);

	private:
		enum class Tab { Code, UsedBy, Picture };

		static std::string Key(const std::string& kind, const std::string& name);
		const AtlasNode* Node(const std::string& key);   // asks the core the first time
		void Navigate(const std::string& key);
		void DrawToolbar(const RedSquirrelTheme& theme);
		void DrawTree(const RedSquirrelTheme& theme);
		void DrawTreeItem(const RedSquirrelTheme& theme, const AtlasItem& item, int depth);
		void DrawReader(const RedSquirrelTheme& theme);
		void DrawCode(const RedSquirrelTheme& theme, const AtlasNode& node);
		void DrawUsedBy(const RedSquirrelTheme& theme, const AtlasNode& node);
		void DrawPicture(const RedSquirrelTheme& theme, const AtlasNode& node);
		void DrawSequence(const RedSquirrelTheme& theme, const AtlasNode& node);
		void DrawOverview(const RedSquirrelTheme& theme);

		void Load(const Json& atlas);
		void DrawList(const char* id, const std::vector<AtlasEntry>& entries, const char* countLabel, const char* explainKind);
		void DrawExplainControls();
		void DrawExplained(const RedSquirrelTheme& theme, float canvasShare);
		// Writes the picture as a page; sharing puts it in the share folder and opens that folder instead.
		void OpenInBrowser(const RedSquirrelTheme& theme, bool sharing);
		std::string LayoutPath() const;
		void SaveLayoutFile() const;

		RedSquirrelBridge& bridge;
		GUI_RedSquirrelChat& chat;
		ImFont* codeFont = nullptr;
		std::string repoId;
		GraphFigure modules;
		GraphView view;
		std::vector<AtlasEntry> mostCalled;
		std::vector<AtlasEntry> mostCalling;
		std::vector<AtlasEntry> hierarchies;
		std::vector<AtlasEntry> entryPoints;
		std::string message;
		bool loaded = false;

		std::map<std::string, AtlasNode> nodes;   // by Key; the core's answers
		std::set<std::string> asked;              // requests out
		std::vector<std::string> trail;           // the path followed, for back and forward
		std::size_t trailAt = 0;
		Tab tab = Tab::Code;
		bool selectTab = false;              // Explain asked for the picture tab
		int nodePicture = 0;                 // which picture the Picture tab shows for the open node
		std::array<char, 256> find{};

		int pictureKind = 0;                 // 0 is the module map; else an index into kExplainKinds
		std::array<char, 256> target{};
		int depth = 3;
		bool explaining = false;             // a request is out
		std::string explainedFor;            // kind and target of the picture shown
		ExplainView explained;               // what the last answer showed
		std::string mermaid;
		GraphFigure explainFigure;
		GraphView explainCanvas;
		std::function<void(const std::string&, int)> openFile;
		std::string flowFor;                 // the node whose flowchart is drawn
		GraphFigure flowFigure;
		GraphView flowCanvas;
		bool flowCut = false;
		std::string sequenceFor;             // function and depth of the sequence shown or asked for
		bool sequenceAsked = false;
		Sequence sequence;
		std::string sequenceMermaid;
		std::string sequenceError;
	};
}
