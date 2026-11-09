#pragma once

#include <functional>
#include <map>
#include <string>
#include <vector>

#include "RedSquirrelBridge.h"
#include "RedSquirrelMarkdown.h"
#include "RedSquirrelTheme.h"

struct ImFont;

namespace redsquirrel
{
	// The PR panel: branches on the left with the reviews made so far; the chosen review on the right as
	// Review (checks, commits, changed functions next to their diff and who they reach), Diff, and the
	// agent's page once it is imported. Everything here is built without a model.
	class GUI_RedSquirrelReviewPanel
	{
	public:
		explicit GUI_RedSquirrelReviewPanel(RedSquirrelBridge& bridge);
		void SetRepository(const std::string& repoId);
		void Draw(const RedSquirrelTheme& theme, bool* open);
		void OnEvent(const Event& event);
		void Review(const std::string& branch);                   // builds it, or shows it when built
		void SetOpenName(std::function<void(const std::string&)> open) { openName = std::move(open); }
		void SetOpenFile(std::function<void(const std::string&, int)> open) { openFile = std::move(open); }
		void SetCodeFont(ImFont* font) { codeFont = font; }
		bool Building() const { return !building.empty(); }

	private:
		struct ReviewData
		{
			Json report;
			std::string when;
		};
		void DrawSide(const RedSquirrelTheme& theme);
		void DrawReview(const RedSquirrelTheme& theme, const ReviewData& data);
		void DrawDiff(const RedSquirrelTheme& theme, const std::string& patch, float height);
		void DrawAgentPage(const RedSquirrelTheme& theme, const ReviewData& data);
		void ImportPage(const std::string& branch);
		std::string AgentPageId(const std::string& branch) const;

		RedSquirrelBridge& bridge;
		std::string repoId;
		std::map<std::string, ReviewData> reviews;   // by branch
		std::string shown;                           // the branch on the right
		std::string building;                        // the branch being built
		std::string error;
		std::string lastBranch;                      // the checked-out branch last frame, to review on switch
		int view = 0;                                // review, diff, agent page
		int selectedFunction = 0;
		std::map<std::string, std::string> agentPages;   // branch -> note id of the imported page
		std::map<std::string, std::vector<MarkdownBlock>> parsed;
		std::function<void(const std::string&)> openName;
		std::function<void(const std::string&, int)> openFile;
		ImFont* codeFont = nullptr;
	};
}
