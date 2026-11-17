#pragma once
#include <chrono>

#include <filesystem>
#include <functional>
#include <memory>
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelBridge.h"
#include "RedSquirrelPrContext.h"
#include "GUI_RedSquirrelCitation.h"
#include "RedSquirrelRules.h"
#include "RedSquirrelPresetLibrary.h"
#include "RedSquirrelPresetLoader.h"
#include "RedSquirrelTheme.h"

struct ImFont;

namespace redsquirrel
{
	// The packet of a pull request for a model outside RedSquirrel: a flow picker (Review, Self-review, Describe, Test plan,
	// Risk check and the team's own), the depth of Gather Context, a preview with a switch and a token count per card, and
	// four ways to deliver it (MCP, prompt file, context file, clipboard). The packet comes from the pr_context command, so
	// the app, the CLI and an MCP client get the same text. Used by My PRs and Reviews.
	class GUI_RedSquirrelPrStudio
	{
	public:
		explicit GUI_RedSquirrelPrStudio(RedSquirrelBridge& bridge) : bridge(bridge) {}
		void SetRoot(const std::filesystem::path& folder);
		void SetCodeFont(ImFont* font) { codeFont = font; }
		// id keeps one state per place ("mine", "review"); prId is 0 for a branch without a pull request.
		void Draw(const RedSquirrelTheme& theme, const std::string& branch, int prId);
		void OnEvent(const Event& event);   // the pr_context answer
		// ui actions: the flow by name, Small or Full, and a delivery (mcp, prompt_file, context_file, clipboard).
		std::string SelectFlow(const std::string& name);
		void SetDepth(bool full);
		std::string DeliverNow(const std::string& how);
		std::vector<std::string> FlowNames();
		// The guideline tags of the flow on show (empty: every card): the Guidelines card is gathered again with them, and
		// Export flow keeps them in the flow file.
		void SetGuidelineTags(const std::vector<std::string>& tags);
		const std::vector<std::string>& GuidelineTagsNow() const { return edit.guidelineTags; }
		// The flow presets beside the packet flows, by section: a preset made of a PR prompt step becomes a packet flow
		// here; any other opens in Flows through this.
		void SetOpenPreset(std::function<void(const std::string& id)> open) { openPreset = std::move(open); }
		std::string PickPreset(const std::string& id);   // the pr.preset action; empty when done, else why not
		int FlowIndex() const { return flowIndex; }
		bool Full() const { return depth == 1; }
		bool HasPacket() const { return packet.is_object(); }
		const PrFlow& Flow() const { return edit; }   // the flow on show with the person's prompts
		// The packet as the person has it now (their prompts, their switches) in the packet schema.
		nlohmann::json ExportJson(const std::string& branch, const std::string& base, const std::string& made) const;

	private:
		void Request(const std::string& branch, int prId);
		void LoadFlows();                       // at once (an action asks for the flows): the first Draw uses StartLoadFlows
		void StartLoadFlows();
		void TakeFlows(std::vector<PrFlow> loaded);
		std::string PacketTextNow() const;
		int TokensNow() const;
		void Deliver(const std::string& branch, int prId, bool promptFile, bool contextFile);
		void DrawFlowPicker(const RedSquirrelTheme& theme);
		void DrawGuidelineTags(const RedSquirrelTheme& theme);
		RuleSet guideRules;          // for the tags of the team's guideline cards, read again when a rules file changed
		RulesFileWatch guideWatch;   // the rules are read again only when a rules file changed
		void DrawPresetPicker(const RedSquirrelTheme& theme);
		FlowPresetLibrary* Presets();
		PresetLoader presetLoader;   // the presets of the open repository, read on a worker
		std::vector<PrFlow> presetFlows;   // presets taken as packet flows this session, kept across LoadFlows
		std::string presetPicked;          // the preset id the picker shows
		std::function<void(const std::string&)> openPreset;
		void DrawCards(const RedSquirrelTheme& theme);
		void DrawDeliver(const RedSquirrelTheme& theme, const std::string& branch, int prId);

		RedSquirrelBridge& bridge;
		std::filesystem::path root;
		ImFont* codeFont = nullptr;
		std::vector<PrFlow> flows;
		bool flowsLoaded = false;
		bool flowsLoading = false;   // LoadPrFlows is on the background queue
		bool guideLoading = false;   // LoadRules is on the background queue
		std::string shownBranch;     // what the last Draw showed: the deliveries use it
		int shownPr = 0;
		int flowIndex = 0;
		int depth = 0;               // 0 Small, 1 Full
		PrFlow edit;                 // the picked flow with the person's changes to its prompts
		std::string editFor;         // the flow name the edit copy was made from
		std::string requestedKey;    // branch|pr|flow|depth of the answer asked for
		bool waiting = false;
		std::chrono::steady_clock::time_point waitingSince;
		std::string error;
		nlohmann::json packet;       // the answer, with every card's text
		std::map<std::string, bool> cardOn;
		std::map<std::string, bool> cardOpen;
		bool promptsOpen = false;
		bool showMcp = false;
		std::string notice;          // what the last delivery did
		std::string importPath;
		bool importOpen = false;
	};
}
