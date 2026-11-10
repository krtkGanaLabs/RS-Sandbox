#include "GUI_RedSquirrelAdoWidgets.h"

#include <algorithm>
#include <functional>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		using namespace ado;

		Token StateTone(ReadyState state)
		{
			return (state == ReadyState::Ok ? Token::Success : state == ReadyState::Blocked ? Token::Error : Token::Warning);
		}

		const char* StateIcon(ReadyState state)
		{
			return (state == ReadyState::Ok ? ICON_FA_CIRCLE_CHECK : state == ReadyState::Blocked ? ICON_FA_CIRCLE_XMARK : ICON_FA_CLOCK);
		}

		Token VoteTone(VoteKind kind)
		{
			switch (kind)
			{
			case VoteKind::Approved:
			case VoteKind::Suggestions: return Token::Success;
			case VoteKind::Waiting: return Token::Warning;
			case VoteKind::Rejected: return Token::Error;
			case VoteKind::None: break;
			}
			return Token::TextMuted;
		}

		const char* VoteIcon(VoteKind kind)
		{
			switch (kind)
			{
			case VoteKind::Approved: return ICON_FA_CHECK;
			case VoteKind::Suggestions: return ICON_FA_CHECK;
			case VoteKind::Waiting: return ICON_FA_CLOCK;
			case VoteKind::Rejected: return ICON_FA_XMARK;
			case VoteKind::None: break;
			}
			return "";
		}

		Token ThreadTone(ThreadState state)
		{
			return (state == ThreadState::Active ? Token::Info : state == ThreadState::Resolved ? Token::Success : Token::TextMuted);
		}

		Token AvatarTone(const std::string& name)
		{
			static const Token tones[] = { Token::Accent, Token::Info, Token::Success, Token::Warning, Token::SynKeyword, Token::SynType,
				Token::SynString, Token::SynFunction };
			return (tones[std::hash<std::string>{}(name) % (sizeof(tones) / sizeof(tones[0]))]);
		}

		// A small capsule in one tone, drawn as text in the flow.
		void Pill(const RedSquirrelTheme& theme, const std::string& label, Token tone)
		{
			PillStyle style = TintedPill(theme, tone, 0.18f);
			style.hoverLift = 0.0f;
			style.height = ImGui::GetTextLineHeight() + theme.metrics.Scaled(6.0f);
			DrawPill(theme, (label + "##pill").c_str(), style);
		}
	}

	Token WorkItemTone(const std::string& type)
	{
		if (type == "Bug")
			return Token::Error;
		if (type == "Task")
			return Token::Warning;
		if (type == "Feature")
			return Token::SynKeyword;
		if (type == "Epic")
			return Token::SquirrelBody;
		return Token::Info;   // User Story, Product Backlog Item
	}

	void DrawAvatar(const RedSquirrelTheme& theme, const std::string& name, float diameter, bool withVote, VoteKind vote)
	{
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float radius = diameter * 0.5f;
		const ImVec2 centre(at.x + radius, at.y + radius);
		const Rgba tone = theme.Get(AvatarTone(name));
		drawList->AddCircleFilled(centre, radius, ToU32(Mix(theme.Get(Token::Surface1), tone, 0.55f)), 32);
		const std::string initials = Initials(name);
		const ImVec2 size = ImGui::CalcTextSize(initials.c_str());
		drawList->AddText(ImVec2(centre.x - size.x * 0.5f, centre.y - size.y * 0.5f), ToU32(theme.Get(Token::Text)), initials.c_str());
		if (withVote && vote != VoteKind::None)
		{
			const float badge = (std::max)(diameter * 0.42f, ImGui::GetFontSize() * 0.75f);
			const ImVec2 badgeCentre(at.x + diameter - badge * 0.35f, at.y + diameter - badge * 0.35f);
			drawList->AddCircleFilled(badgeCentre, badge * 0.5f + 1.5f, ToU32(theme.Get(Token::Surface0)), 20);
			drawList->AddCircleFilled(badgeCentre, badge * 0.5f, ToU32(theme.Get(VoteTone(vote))), 20);
			const char* icon = VoteIcon(vote);
			ImFont* font = ImGui::GetFont();
			const float iconSize = badge * 0.7f;
			const ImVec2 iconBox = font->CalcTextSizeA(iconSize, 1000.0f, 0.0f, icon);
			drawList->AddText(font, iconSize, ImVec2(badgeCentre.x - iconBox.x * 0.5f, badgeCentre.y - iconBox.y * 0.5f),
				ToU32(theme.Get(Token::Surface0)), icon);
		}
		ImGui::Dummy(ImVec2(diameter, diameter));
		if (ImGui::IsItemHovered())
			ImGui::SetTooltip("%s%s%s", name.c_str(), withVote ? " · " : "", withVote ? VoteLabel(vote) : "");
	}

	void DrawPullRequestHeader(const RedSquirrelTheme& theme, const PullRequest& pullRequest, ReadyState overall)
	{
		TextColoredWrapped(ToVec4(theme.Get(Token::TextMuted)), ICON_FA_CODE_PULL_REQUEST "  Pull request !%d", pullRequest.id);
		ImGui::PushTextWrapPos(0.0f);   // long PR titles wrap at the panel's edge
		TitleText(theme, pullRequest.title.c_str());
		ImGui::PopTextWrapPos();
		const std::string state = pullRequest.draft ? "Draft" : pullRequest.status.empty() ? "Active"
			: std::string(1, static_cast<char>(std::toupper(static_cast<unsigned char>(pullRequest.status[0])))) + pullRequest.status.substr(1);
		Pill(theme, state, pullRequest.draft ? Token::TextMuted : pullRequest.status == "completed" ? Token::Accent : Token::Info);
		ImGui::SameLine();
		Pill(theme, std::string(StateIcon(overall)) + "  " + (overall == ReadyState::Ok ? "Ready to merge" : overall == ReadyState::Blocked ? "Blocked" : "Waiting"),
			StateTone(overall));
		if (!pullRequest.autoCompleteBy.empty())
		{
			ImGui::SameLine();
			Pill(theme, ICON_FA_BOLT "  Auto-complete", Token::Success);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Set by %s: it completes once every policy passes.", pullRequest.autoCompleteBy.c_str());
		}
		// The branches as two code chips with an arrow, and who opened it.
		const float avatar = ImGui::GetTextLineHeight() * 1.3f;
		DrawAvatar(theme, pullRequest.createdBy, avatar);
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", pullRequest.createdBy.c_str());
		ImGui::SameLine();
		Pill(theme, std::string(ICON_FA_CODE_BRANCH "  ") + pullRequest.sourceBranch, Token::TextSecondary);
		ImGui::SameLine();
		ImGui::TextDisabled(ICON_FA_ARROW_RIGHT);
		ImGui::SameLine();
		Pill(theme, std::string(ICON_FA_CODE_BRANCH "  ") + pullRequest.targetBranch, Token::TextSecondary);
		if (pullRequest.mergeStatus == "conflicts")
		{
			ImGui::SameLine();
			Pill(theme, ICON_FA_TRIANGLE_EXCLAMATION "  Conflicts", Token::Error);
		}
	}

	void DrawReviewers(const RedSquirrelTheme& theme, const PullRequest& pullRequest)
	{
		if (pullRequest.reviewers.empty())
		{
			TextDisabledWrapped("No reviewers yet.");
			return;
		}
		const float avatar = ImGui::GetTextLineHeight() * 1.9f;
		for (std::size_t index = 0; index < pullRequest.reviewers.size(); ++index)
		{
			const Reviewer& reviewer = pullRequest.reviewers[index];
			const VoteKind vote = VoteKindOf(reviewer.vote);
			ImGui::PushID(static_cast<int>(index));
			DrawAvatar(theme, reviewer.name, avatar, true, vote);
			ImGui::SameLine();
			ImGui::BeginGroup();
			ImGui::TextUnformatted(reviewer.name.c_str());
			TextColoredWrapped(ToVec4(theme.Get(VoteTone(vote))), "%s%s", VoteLabel(vote), reviewer.required ? "  ·  required" : "");
			ImGui::EndGroup();
			ImGui::PopID();
		}
	}

	void DrawPolicyRow(const RedSquirrelTheme& theme, const Policy& policy)
	{
		const PolicyKind kind = PolicyKindOf(policy.name);
		const char* icon = kind == PolicyKind::Build ? ICON_FA_GEARS : kind == PolicyKind::Reviewers ? ICON_FA_USERS
			: kind == PolicyKind::WorkItems ? ICON_FA_LINK : kind == PolicyKind::Comments ? ICON_FA_COMMENTS : ICON_FA_SHIELD_HALVED;
		const ReadyState state = PolicyState(policy);
		ImGui::TextColored(ToVec4(theme.Get(StateTone(state))), "%s", StateIcon(state));
		ImGui::SameLine();
		ImGui::TextDisabled("%s", icon);
		ImGui::SameLine();
		ImGui::TextUnformatted(policy.name.c_str());
		ImGui::SameLine();
		const std::string words = policy.status == "notApplicable" ? "not needed" : policy.status;
		TextColoredWrapped(ToVec4(theme.Get(state == ReadyState::Ok ? Token::TextMuted : StateTone(state))), "%s%s", words.c_str(),
			policy.blocking ? "  ·  required" : "  ·  optional");
	}

	void DrawThreadCard(const RedSquirrelTheme& theme, const Thread& thread, bool highlighted, const ThreadActions& actions)
	{
		ImGui::PushID(thread.id);
		const ThreadState state = ThreadStateOf(thread.status);
		if (highlighted)
			ImGui::PushStyleColor(ImGuiCol_Border, ToVec4(theme.Get(Token::Accent)));
		if (BeginFlatCard(theme, "##thread"))
		{
			Pill(theme, ThreadStateLabel(state), ThreadTone(state));
			if (!thread.filePath.empty())
			{
				const std::string relPath = RepositoryPath(thread.filePath);
				const std::string where = relPath + (thread.line > 0 ? ":" + std::to_string(thread.line) : "");
				ImGui::SameLine();
				if (Link(theme, "##where", where.c_str()) && actions.openFile)
					actions.openFile(relPath, thread.line);
				if (ImGui::IsItemHovered())
					ImGui::SetTooltip("Open it in the reader");
				if (thread.line > 0 && actions.showInDiff)
				{
					ImGui::SameLine();
					if (Link(theme, "##inDiff", ICON_FA_CODE_COMPARE "  in the diff") )
						actions.showInDiff(relPath, thread.line);
				}
			}
			const float avatar = ImGui::GetTextLineHeight() * 1.4f;
			bool first = true;
			for (std::size_t index = 0; index < thread.comments.size(); ++index)
			{
				const ThreadComment& comment = thread.comments[index];
				if (comment.system)
					continue;
				ImGui::PushID(static_cast<int>(index));
				if (!first)
					ImGui::Indent(avatar + theme.metrics.Scaled(8.0f));   // replies sit under the first comment
				DrawAvatar(theme, comment.author, avatar);
				ImGui::SameLine();
				ImGui::BeginGroup();
				TextColoredWrapped(ToVec4(theme.Get(Token::TextSecondary)), "%s", comment.author.c_str());
				ImGui::PushTextWrapPos(0.0f);
				ImGui::TextUnformatted(comment.text.c_str());   // as written: people's words, never run or rendered as markup
				ImGui::PopTextWrapPos();
				ImGui::EndGroup();
				if (!first)
					ImGui::Unindent(avatar + theme.metrics.Scaled(8.0f));
				first = false;
				ImGui::PopID();
			}
		}
		EndFlatCard();
		if (highlighted)
			ImGui::PopStyleColor();
		ImGui::PopID();
	}

	bool DrawWorkItemCard(const RedSquirrelTheme& theme, const WorkItem& workItem, float width, int activePullRequest, bool mine)
	{
		ImGui::PushID(workItem.id);
		const float pad = theme.metrics.Scaled(10.0f);
		const float line = ImGui::GetTextLineHeightWithSpacing();
		const float avatar = ImGui::GetTextLineHeight() * 1.2f;
		const float height = pad * 2.0f + line * 3.0f;
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const bool clicked = ImGui::InvisibleButton("##card", ImVec2(width, height));
		const bool hovered = ImGui::IsItemHovered();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImVec2 end(at.x + width, at.y + height);
		const float rounding = theme.metrics.Scaled(8.0f);
		const Rgba ground = theme.Get(hovered ? Token::Surface2 : Token::Surface1);
		drawList->AddRectFilled(at, end, ToU32(ground), rounding);
		drawList->AddRect(at, end, ToU32(theme.Get(mine ? Token::Accent : Token::Border)), rounding);
		drawList->AddRectFilled(at, ImVec2(at.x + theme.metrics.Scaled(4.0f), end.y), ToU32(theme.Get(WorkItemTone(workItem.type))), rounding,
			ImDrawFlags_RoundCornersLeft);
		drawList->PushClipRect(at, ImVec2(end.x - pad * 0.5f, end.y), true);
		const float left = at.x + pad + theme.metrics.Scaled(4.0f);
		// Line 1: type and id, the PR badge on the right.
		const std::string head = workItem.type + " " + std::to_string(workItem.id);
		drawList->AddText(ImVec2(left, at.y + pad), ToU32(theme.Get(WorkItemTone(workItem.type))), head.c_str());
		if (activePullRequest > 0)
		{
			const std::string badge = ICON_FA_CODE_PULL_REQUEST " " + std::to_string(activePullRequest);
			const ImVec2 size = ImGui::CalcTextSize(badge.c_str());
			const ImVec2 min(end.x - pad - size.x - theme.metrics.Scaled(10.0f), at.y + pad - theme.metrics.Scaled(2.0f));
			const ImVec2 max(end.x - pad, min.y + size.y + theme.metrics.Scaled(4.0f));
			drawList->AddRectFilled(min, max, ToU32(Mix(ground, theme.Get(Token::Info), 0.25f)), (max.y - min.y) * 0.5f);
			drawList->AddText(ImVec2(min.x + theme.metrics.Scaled(5.0f), min.y + theme.metrics.Scaled(2.0f)), ToU32(theme.Get(Token::Info)), badge.c_str());
		}
		// Line 2: the title, cut at the edge (the full one in the tooltip).
		drawList->AddText(ImVec2(left, at.y + pad + line), ToU32(theme.Get(Token::Text)), workItem.title.c_str());
		// Line 3: state dot and state, priority, the assignee's avatar and name.
		const float third = at.y + pad + line * 2.0f;
		const float dot = ImGui::GetTextLineHeight() * 0.22f;
		const Token stateTone = workItem.state == "Closed" || workItem.state == "Done" || workItem.state == "Resolved" ? Token::Success
			: workItem.state == "New" ? Token::TextMuted : Token::Info;
		drawList->AddCircleFilled(ImVec2(left + dot, third + ImGui::GetTextLineHeight() * 0.5f), dot, ToU32(theme.Get(stateTone)));
		std::string meta = workItem.state + (workItem.priority > 0 ? "  ·  P" + std::to_string(workItem.priority) : "");
		drawList->AddText(ImVec2(left + dot * 3.0f, third), ToU32(theme.Get(Token::TextMuted)), meta.c_str());
		// The assignee at the right: avatar and name, or the avatar alone when the card is too narrow for both.
		const float metaEnd = left + dot * 3.0f + ImGui::CalcTextSize(meta.c_str()).x + pad;
		std::string who = workItem.assignedTo.empty() ? "Unassigned" : workItem.assignedTo;
		float whoWidth = ImGui::CalcTextSize(who.c_str()).x;
		if (!workItem.assignedTo.empty() && end.x - pad - whoWidth - avatar - theme.metrics.Scaled(4.0f) < metaEnd)
		{
			who.clear();
			whoWidth = 0.0f;
		}
		const float whoX = end.x - pad - whoWidth;
		if (!who.empty())
			drawList->AddText(ImVec2(whoX, third), ToU32(theme.Get(workItem.assignedTo.empty() ? Token::TextMuted : Token::TextSecondary)), who.c_str());
		if (!workItem.assignedTo.empty())
		{
			const ImVec2 centre(whoX - avatar * 0.5f - theme.metrics.Scaled(4.0f), third + ImGui::GetTextLineHeight() * 0.5f);
			drawList->AddCircleFilled(centre, avatar * 0.5f, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(AvatarTone(workItem.assignedTo)), 0.55f)), 24);
			const std::string initials = Initials(workItem.assignedTo);
			ImFont* font = ImGui::GetFont();
			const float small = ImGui::GetFontSize() * 0.72f;
			const ImVec2 size = font->CalcTextSizeA(small, 1000.0f, 0.0f, initials.c_str());
			drawList->AddText(font, small, ImVec2(centre.x - size.x * 0.5f, centre.y - size.y * 0.5f), ToU32(theme.Get(Token::Text)), initials.c_str());
		}
		drawList->PopClipRect();
		if (hovered)
			ImGui::SetTooltip("%s\n%s", workItem.title.c_str(), activePullRequest > 0 ? "Open it; its pull request is one click further" : "Open it");
		ImGui::PopID();
		return clicked;
	}

	void DrawColumnHead(const RedSquirrelTheme& theme, const std::string& name, std::size_t count, float width)
	{
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float height = ImGui::GetFrameHeight();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddRectFilled(at, ImVec2(at.x + width, at.y + height), ToU32(theme.Get(Token::Surface1)), height * 0.5f);
		const float textY = at.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
		drawList->AddText(ImVec2(at.x + theme.metrics.Scaled(12.0f), textY), ToU32(theme.Get(Token::Text)), name.c_str());
		const std::string number = std::to_string(count);
		const ImVec2 size = ImGui::CalcTextSize(number.c_str());
		drawList->AddText(ImVec2(at.x + width - size.x - theme.metrics.Scaled(12.0f), textY), ToU32(theme.Get(Token::TextMuted)), number.c_str());
		ImGui::Dummy(ImVec2(width, height));
	}
}
