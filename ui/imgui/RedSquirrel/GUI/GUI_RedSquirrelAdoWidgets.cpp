#include "GUI_RedSquirrelAdoWidgets.h"

#include <algorithm>
#include <cctype>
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

		// A capsule in one tone with a ring, like the graph's nodes; one control high so text beside it lines up.
		void Pill(const RedSquirrelTheme& theme, const std::string& label, Token tone)
		{
			PillStyle style = TintedPill(theme, tone, 0.16f);
			style.hoverLift = 0.0f;
			style.outline = true;
			style.surface = Token::Surface1;
			DrawPill(theme, (label + "##pill").c_str(), style);
		}

		float PillWidth(const RedSquirrelTheme& theme, const std::string& label)
		{
			return (ImGui::CalcTextSize(label.c_str()).x + theme.metrics.Space(3) * 2.0f);
		}

		// The text cut to a width with "..." at its end.
		std::string Fitted(const std::string& text, float width)
		{
			if (ImGui::CalcTextSize(text.c_str()).x <= width)
				return text;
			std::string cut = text;
			while (!cut.empty() && ImGui::CalcTextSize((cut + "...").c_str()).x > width)
			{
				cut.pop_back();
				while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80)
					cut.pop_back();   // never half a UTF-8 letter
				if (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0x80) != 0)
					cut.pop_back();
			}
			return (cut + "...");
		}
	}

	bool DrawNodePill(const RedSquirrelTheme& theme, const std::string& label, Token tone, float maxWidth)
	{
		if (maxWidth > 0.0f && PillWidth(theme, label) > maxWidth)
		{   // too long for its room: cut with "...", the whole label in the tooltip
			const std::size_t idAt = label.find("##");
			const std::string text = label.substr(0, idAt);
			const std::string shown = Fitted(text, maxWidth - theme.metrics.Space(3) * 2.0f) + (idAt == std::string::npos ? "##" + text : label.substr(idAt));
			const bool clicked = DrawNodePill(theme, shown, tone, 0.0f);
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("%s", text.c_str());
			return clicked;
		}
		PillStyle style = TintedPill(theme, tone, 0.16f);
		style.hoverLift = 0.08f;
		style.tag = true;
		style.outline = true;
		style.surface = Token::Surface1;
		return (DrawPill(theme, label.c_str(), style));
	}

	float NodePillWidth(const RedSquirrelTheme& theme, const std::string& label)
	{
		return (PillWidth(theme, label.substr(0, label.find("##"))));
	}

	bool DrawNodeRow(const RedSquirrelTheme& theme, Token tone, const char* stateIcon, const char* kindIcon, const std::string& name,
		const std::string& detail, const std::string& right, Token rightTone, bool selected, bool twoLines)
	{
		const float band = RowHeight(theme);   // the first line's band: icons, name and chip on its middle
		const float height = twoLines ? band + ImGui::GetTextLineHeight() + theme.metrics.Space(1) : band;
		const float width = ImGui::GetContentRegionAvail().x;
		const ImVec2 min = ImGui::GetCursorScreenPos();
		const ImVec2 max(min.x + width, min.y + height);
		// An invisible button labelled with the name: clickable, and findable by a UI script by its words.
		const bool clicked = ImGui::InvisibleButton((name + "##node").c_str(), ImVec2((std::max)(width, 1.0f), height));
		const bool hovered = ImGui::IsItemHovered();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		PillStyle style = TintedPill(theme, selected ? Token::Accent : tone, selected ? 0.20f : hovered ? 0.14f : 0.08f);
		style.outline = true;
		style.surface = Token::Surface1;
		DrawPillShape(drawList, theme, min, max, style, false, theme.metrics.Scaled(theme.metrics.radiusMedium));
		const float pad = theme.metrics.Space(3);
		const float textY = min.y + (band - ImGui::GetTextLineHeight()) * 0.5f;
		float x = min.x + pad;
		DrawLoggedText(drawList, ImVec2(x, textY), ToU32(theme.Get(tone)), stateIcon);
		x += ImGui::CalcTextSize(stateIcon).x + theme.metrics.Space(2);
		if (kindIcon != nullptr)
			DrawLoggedText(drawList, ImVec2(x, textY), ToU32(theme.Get(Token::TextMuted)), kindIcon);
		if (kindIcon != nullptr || !twoLines)
			x += ImGui::GetFontSize() * 1.25f + theme.metrics.Space(1);   // the slot is kept without an icon, so every name starts in one column
		// The right chip first, so the name and the detail know how much room is left.
		float rightStart = max.x - pad;
		if (!right.empty())
		{
			const float chipWidth = PillWidth(theme, right) - theme.metrics.Space(2);
			const float chipHeight = band - theme.metrics.Space(2) * 2.0f;
			const ImVec2 chipMin(max.x - pad * 0.5f - chipWidth, min.y + (band - chipHeight) * 0.5f);
			PillStyle chip = TintedPill(theme, rightTone, 0.18f);
			chip.surface = Token::Surface1;
			DrawPillShape(drawList, theme, chipMin, ImVec2(chipMin.x + chipWidth, chipMin.y + chipHeight), chip, false);
			const ImVec2 rightSize = ImGui::CalcTextSize(right.c_str());
			DrawLoggedText(drawList, ImVec2(chipMin.x + (chipWidth - rightSize.x) * 0.5f, textY), ToU32(theme.Get(rightTone)), right.c_str());
			rightStart = chipMin.x - theme.metrics.Space(2);
		}
		const std::string shownName = Fitted(name, rightStart - x);
		DrawLoggedText(drawList, ImVec2(x, textY), ToU32(theme.Get(Token::Text)), shownName.c_str());
		bool cut = shownName != name;
		if (twoLines)
		{   // the detail on its own line under the name, the whole width
			const std::string shownDetail = Fitted(detail, max.x - pad - x);
			cut = cut || shownDetail != detail;
			DrawLoggedText(drawList, ImVec2(x, textY + ImGui::GetTextLineHeight() + theme.metrics.Space(1)), ToU32(theme.Get(Token::TextMuted)), shownDetail.c_str());
			if (hovered && cut)
				ImGui::SetTooltip("%s\n%s", name.c_str(), detail.c_str());
			return clicked;
		}
		x += ImGui::CalcTextSize(shownName.c_str()).x + theme.metrics.Space(2);
		if (!detail.empty() && rightStart - x > ImGui::GetFontSize() * 3.0f)
		{
			const std::string shownDetail = Fitted(detail, rightStart - x);
			cut = cut || shownDetail != detail;
			DrawLoggedText(drawList, ImVec2(x, textY), ToU32(theme.Get(Token::TextMuted)), shownDetail.c_str());
		}
		else
			cut = cut || !detail.empty();
		if (hovered && cut)
			ImGui::SetTooltip("%s%s%s", name.c_str(), detail.empty() ? "" : " · ", detail.c_str());
		return clicked;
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
		DrawLoggedText(drawList, ImVec2(centre.x - size.x * 0.5f, centre.y - size.y * 0.5f), ToU32(theme.Get(Token::Text)), initials.c_str());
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
			DrawLoggedText(drawList, font, iconSize, ImVec2(badgeCentre.x - iconBox.x * 0.5f, badgeCentre.y - iconBox.y * 0.5f), ToU32(theme.Get(Token::Surface0)), icon);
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
		// Who opened it, then the branches as two pills with an arrow: one row, every piece on the control's middle.
		DrawAvatar(theme, pullRequest.createdBy, ImGui::GetFrameHeight());
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::TextColored(ToVec4(theme.Get(Token::TextSecondary)), "%s", pullRequest.createdBy.c_str());
		ImGui::SameLine(0.0f, theme.metrics.Space(3));
		const std::string target = std::string(ICON_FA_CODE_BRANCH "  ") + pullRequest.targetBranch + "##target";
		const float arrow = ImGui::CalcTextSize(ICON_FA_ARROW_RIGHT).x + ImGui::GetStyle().ItemSpacing.x * 2.0f;
		DrawNodePill(theme, std::string(ICON_FA_CODE_BRANCH "  ") + pullRequest.sourceBranch + "##source", Token::SynFunction,
			ImGui::GetContentRegionAvail().x - NodePillWidth(theme, target) - arrow);
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::TextDisabled(ICON_FA_ARROW_RIGHT);
		ImGui::SameLine();
		DrawNodePill(theme, target, Token::SynFunction);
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
		// One row each: the avatar with its vote badge, the name, and the vote as a pill at the right.
		const float avatar = ImGui::GetFrameHeight();
		for (std::size_t index = 0; index < pullRequest.reviewers.size(); ++index)
		{
			const Reviewer& reviewer = pullRequest.reviewers[index];
			const VoteKind vote = VoteKindOf(reviewer.vote);
			ImGui::PushID(static_cast<int>(index));
			DrawAvatar(theme, reviewer.name, avatar, true, vote);
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			ImGui::TextUnformatted(reviewer.name.c_str());
			const std::string voteText = std::string(VoteLabel(vote)) + (reviewer.required ? " · required" : "");
			const float voteWidth = PillWidth(theme, voteText);
			ImGui::SameLine((std::max)(ImGui::GetContentRegionMax().x - voteWidth, ImGui::GetCursorPosX() + theme.metrics.Space(2)));
			Pill(theme, voteText, vote == VoteKind::None ? Token::TextMuted : VoteTone(vote));
			ImGui::PopID();
		}
	}

	void DrawPolicyRow(const RedSquirrelTheme& theme, const Policy& policy)
	{
		const PolicyKind kind = PolicyKindOf(policy.name);
		const char* icon = kind == PolicyKind::Build ? ICON_FA_GEARS : kind == PolicyKind::Reviewers ? ICON_FA_USERS
			: kind == PolicyKind::WorkItems ? ICON_FA_LINK : kind == PolicyKind::Comments ? ICON_FA_COMMENTS : ICON_FA_SHIELD_HALVED;
		const ReadyState state = PolicyState(policy);
		const std::string words = policy.status == "notApplicable" ? "not needed" : policy.status;
		DrawNodeRow(theme, StateTone(state), StateIcon(state), icon, policy.name, words, policy.blocking ? "required" : "optional",
			policy.blocking ? Token::Warning : Token::TextMuted);
	}

	void DrawReadinessRow(const RedSquirrelTheme& theme, ReadyState state, const std::string& label, const std::string& detail)
	{
		DrawNodeRow(theme, StateTone(state), StateIcon(state), nullptr, label, detail, std::string(), Token::TextMuted);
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

	static bool OnHold(const WorkItem& workItem)
	{
		std::string lower = workItem.tags;
		std::transform(lower.begin(), lower.end(), lower.begin(), [](unsigned char letter) { return static_cast<char>(std::tolower(letter)); });
		for (const char* tag : { "todescribe", "toreview", "todiscuss" })
			if (lower.find(tag) != std::string::npos)
				return true;
		return false;
	}

	bool DrawWorkItemCard(const RedSquirrelTheme& theme, const WorkItem& workItem, float width, int activePullRequest, bool mine)
	{
		ImGui::PushID(workItem.id);
		const float pad = theme.metrics.Scaled(10.0f);
		const float line = ImGui::GetTextLineHeightWithSpacing();
		const float avatar = ImGui::GetTextLineHeight() * 1.2f;
		const float height = pad * 2.0f + line * 3.0f;
		const ImVec2 at = ImGui::GetCursorScreenPos();
		// Labelled "#1145 title" so a UI script can click a story by its number.
		const bool clicked = ImGui::InvisibleButton(("#" + std::to_string(workItem.id) + " " + workItem.title + "##card").c_str(), ImVec2(width, height));
		const bool hovered = ImGui::IsItemHovered();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const ImVec2 end(at.x + width, at.y + height);
		// Shaped like a graph node: tinted by the item's type with a ring in it; mine wears the accent ring.
		const float rounding = theme.metrics.Scaled(theme.metrics.radiusMedium);
		const Rgba typeTone = theme.Get(WorkItemTone(workItem.type));
		const Rgba ground = Mix(theme.Get(Token::Surface1), typeTone, hovered ? 0.16f : 0.08f);
		drawList->AddRectFilled(at, end, ToU32(ground), rounding);
		drawList->AddRect(at, end, ToU32(mine ? theme.Get(Token::Accent) : Mix(theme.Get(Token::Border), typeTone, 0.6f)), rounding, 0, mine ? 2.0f : 1.5f);
		drawList->PushClipRect(at, ImVec2(end.x - pad * 0.5f, end.y), true);
		const float left = at.x + pad;
		// Line 1: type and id, the PR badge on the right.
		const std::string head = workItem.type + " " + std::to_string(workItem.id);
		DrawLoggedText(drawList, ImVec2(left, at.y + pad), ToU32(theme.Get(WorkItemTone(workItem.type))), head.c_str());
		if (OnHold(workItem))
		{
			// ToDescribe, ToReview and ToDiscuss mean the story waits for people: a warn chip after the type and id.
			const char* hold = "On hold";
			const ImVec2 size = ImGui::CalcTextSize(hold);
			const ImVec2 min(left + ImGui::CalcTextSize(head.c_str()).x + theme.metrics.Scaled(8.0f), at.y + pad - theme.metrics.Scaled(2.0f));
			const ImVec2 max(min.x + size.x + theme.metrics.Scaled(20.0f), min.y + size.y + theme.metrics.Scaled(4.0f));
			drawList->AddRectFilled(min, max, ToU32(Mix(ground, theme.Get(Token::Warning), 0.25f)), (max.y - min.y) * 0.5f);
			drawList->AddCircleFilled(ImVec2(min.x + theme.metrics.Scaled(8.0f), (min.y + max.y) * 0.5f), theme.metrics.Scaled(3.0f), ToU32(theme.Get(Token::Warning)));
			DrawLoggedText(drawList, ImVec2(min.x + theme.metrics.Scaled(14.0f), min.y + theme.metrics.Scaled(2.0f)), ToU32(theme.Get(Token::Warning)), hold);
		}
		if (activePullRequest > 0)
		{
			const std::string badge = ICON_FA_CODE_PULL_REQUEST " " + std::to_string(activePullRequest);
			const ImVec2 size = ImGui::CalcTextSize(badge.c_str());
			const ImVec2 min(end.x - pad - size.x - theme.metrics.Scaled(10.0f), at.y + pad - theme.metrics.Scaled(2.0f));
			const ImVec2 max(end.x - pad, min.y + size.y + theme.metrics.Scaled(4.0f));
			drawList->AddRectFilled(min, max, ToU32(Mix(ground, theme.Get(Token::Info), 0.25f)), (max.y - min.y) * 0.5f);
			DrawLoggedText(drawList, ImVec2(min.x + theme.metrics.Scaled(5.0f), min.y + theme.metrics.Scaled(2.0f)), ToU32(theme.Get(Token::Info)), badge.c_str());
		}
		// Line 2: the title, cut at the edge (the full one in the tooltip).
		const std::string title = Fitted(workItem.title, end.x - pad - left);
		DrawLoggedText(drawList, ImVec2(left, at.y + pad + line), ToU32(theme.Get(Token::Text)), title.c_str());
		// Line 3: state dot and state, priority, the assignee's avatar and name.
		const float third = at.y + pad + line * 2.0f;
		const float dot = ImGui::GetTextLineHeight() * 0.22f;
		const Token stateTone = workItem.state == "Closed" || workItem.state == "Done" || workItem.state == "Resolved" ? Token::Success
			: workItem.state == "New" ? Token::TextMuted : Token::Info;
		drawList->AddCircleFilled(ImVec2(left + dot, third + ImGui::GetTextLineHeight() * 0.5f), dot, ToU32(theme.Get(stateTone)));
		std::string meta = workItem.state + (workItem.priority > 0 ? "  ·  P" + std::to_string(workItem.priority) : "");
		DrawLoggedText(drawList, ImVec2(left + dot * 3.0f, third), ToU32(theme.Get(Token::TextMuted)), meta.c_str());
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
			DrawLoggedText(drawList, ImVec2(whoX, third), ToU32(theme.Get(workItem.assignedTo.empty() ? Token::TextMuted : Token::TextSecondary)), who.c_str());
		if (!workItem.assignedTo.empty())
		{
			const ImVec2 centre(whoX - avatar * 0.5f - theme.metrics.Scaled(4.0f), third + ImGui::GetTextLineHeight() * 0.5f);
			drawList->AddCircleFilled(centre, avatar * 0.5f, ToU32(Mix(theme.Get(Token::Surface1), theme.Get(AvatarTone(workItem.assignedTo)), 0.55f)), 24);
			const std::string initials = Initials(workItem.assignedTo);
			ImFont* font = ImGui::GetFont();
			const float small = ImGui::GetFontSize() * 0.72f;
			const ImVec2 size = font->CalcTextSizeA(small, 1000.0f, 0.0f, initials.c_str());
			DrawLoggedText(drawList, font, small, ImVec2(centre.x - size.x * 0.5f, centre.y - size.y * 0.5f), ToU32(theme.Get(Token::Text)), initials.c_str());
		}
		drawList->PopClipRect();
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));   // a gap between cards in a column
		if (hovered)
			ImGui::SetTooltip("%s\n%s", workItem.title.c_str(), activePullRequest > 0 ? "Open it; its pull request is one click further" : "Open it");
		ImGui::PopID();
		return clicked;
	}

	void DrawColumnHead(const RedSquirrelTheme& theme, const std::string& name, std::size_t count, float width)
	{
		// A pill the column's width with its name, and the count in a small pill of its own at the right.
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const float height = ImGui::GetFrameHeight();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		PillStyle style = TintedPill(theme, Token::TextSecondary, 0.08f);
		style.outline = true;
		style.surface = Token::Surface1;
		DrawPillShape(drawList, theme, at, ImVec2(at.x + width, at.y + height), style, false);
		const float textY = at.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
		DrawLoggedText(drawList, ImVec2(at.x + theme.metrics.Space(3), textY), ToU32(theme.Get(Token::Text)), name.c_str());
		const std::string number = std::to_string(count);
		const ImVec2 size = ImGui::CalcTextSize(number.c_str());
		const float countHeight = height - theme.metrics.Space(1) * 2.0f;
		const float countWidth = (std::max)(countHeight, size.x + theme.metrics.Space(2) * 2.0f);
		const ImVec2 countMin(at.x + width - theme.metrics.Space(1) - countWidth, at.y + theme.metrics.Space(1));
		PillStyle countStyle = TintedPill(theme, count > 0 ? Token::Info : Token::TextMuted, 0.22f);
		countStyle.surface = Token::Surface1;
		DrawPillShape(drawList, theme, countMin, ImVec2(countMin.x + countWidth, countMin.y + countHeight), countStyle, false);
		DrawLoggedText(drawList, ImVec2(countMin.x + (countWidth - size.x) * 0.5f, textY), ToU32(theme.Get(count > 0 ? Token::Info : Token::TextMuted)), number.c_str());
		ImGui::Dummy(ImVec2(width, height));
		ImGui::Dummy(ImVec2(0.0f, theme.metrics.Space(1)));
	}
}
