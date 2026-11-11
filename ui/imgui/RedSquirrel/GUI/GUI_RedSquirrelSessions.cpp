#include "GUI_RedSquirrelSessions.h"

#include <algorithm>

#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelUserData.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		// Sessions made by hand and the active one live in UserData/sessions.json, so they survive a restart or a crash.
		std::vector<std::string> SavedManual()
		{
			std::vector<std::string> names;
			const nlohmann::json saved = UserDataStore::Instance().Value("sessions", "manual");
			if (saved.is_array())
				for (const nlohmann::json& name : saved)
					if (name.is_string() && !name.get<std::string>().empty())
						names.push_back(name.get<std::string>());
			return names;
		}
	}

	GUI_RedSquirrelSessions::GUI_RedSquirrelSessions()
	{
		sessions.push_back({ "global", "Global", "whole repository", "", 0, WorkSession::Kind::Global, 0 });
	}

	Rgba GUI_RedSquirrelSessions::Colour(int index)
	{
		// Grey for Global, then six colours that read apart on the dark and the light ground.
		static const Rgba colours[] = {
			{ 0.47f, 0.47f, 0.47f, 1.0f }, { 0.35f, 0.66f, 0.95f, 1.0f }, { 0.30f, 0.76f, 0.54f, 1.0f }, { 0.88f, 0.64f, 0.23f, 1.0f },
			{ 0.82f, 0.42f, 0.85f, 1.0f }, { 0.25f, 0.76f, 0.79f, 1.0f }, { 0.94f, 0.54f, 0.52f, 1.0f },
		};
		return index <= 0 ? colours[0] : colours[1 + (index - 1) % 6];
	}

	void GUI_RedSquirrelSessions::Refresh(const std::vector<SessionSeed>& pullRequests, const std::vector<std::string>& activeBranches)
	{
		if (!manualLoaded)
		{
			manual = SavedManual();
			manualLoaded = true;
		}
		std::vector<WorkSession> next;
		next.push_back(sessions.front());
		std::vector<std::string> taken;
		for (const SessionSeed& seed : pullRequests)
		{
			if (!seed.mine && !seed.reviewer)
				continue;
			WorkSession session;
			session.id = "pr:" + std::to_string(seed.pullRequest);
			session.name = "!" + std::to_string(seed.pullRequest) + " " + seed.title;
			session.detail = seed.reviewer ? "you review" : "yours";
			session.branch = seed.branch;
			session.pullRequest = seed.pullRequest;
			session.kind = seed.reviewer ? WorkSession::Kind::Review : WorkSession::Kind::Mine;
			next.push_back(session);
			taken.push_back(seed.branch);
		}
		for (const std::string& branch : activeBranches)
		{
			if (std::find(taken.begin(), taken.end(), branch) != taken.end())
				continue;
			next.push_back({ "branch:" + branch, branch, "local branch", branch, 0, WorkSession::Kind::Branch, 0 });
		}
		for (const std::string& name : manual)
			next.push_back({ "manual:" + name, name, "by hand", "", 0, WorkSession::Kind::Manual, 0 });
		// A colour per session that stays put while the list changes: from its id, not its place in the list.
		for (WorkSession& session : next)
			if (session.kind != WorkSession::Kind::Global)
				session.colour = 1 + static_cast<int>(std::hash<std::string>{}(session.id) % 6);
		sessions = std::move(next);
		if (activeId == "global" && sessions.size() > 1)
		{
			const nlohmann::json kept = UserDataStore::Instance().Value("sessions", "active");
			const std::string saved = kept.is_string() ? kept.get<std::string>() : std::string();
			for (const WorkSession& session : sessions)
				if (session.id == saved && !saved.empty())
					Activate(saved);
		}
	}

	void GUI_RedSquirrelSessions::RememberChat(const std::string& conversationId, const std::string& sessionId)
	{
		if (conversationId.empty() || sessionId.empty())
			return;
		nlohmann::json chats = UserDataStore::Instance().Value("sessions", "chats");
		if (!chats.is_object())
			chats = nlohmann::json::object();
		chats[conversationId] = sessionId;
		UserDataStore::Instance().SetValue("sessions", "chats", chats);
	}

	std::string GUI_RedSquirrelSessions::ChatSession(const std::string& conversationId)
	{
		if (conversationId.empty())
			return {};
		const nlohmann::json chats = UserDataStore::Instance().Value("sessions", "chats");
		if (!chats.is_object() || !chats.contains(conversationId) || !chats.at(conversationId).is_string())
			return {};
		return chats.at(conversationId).get<std::string>();
	}

	std::map<std::string, std::string> GUI_RedSquirrelSessions::ChatSessions()
	{
		std::map<std::string, std::string> kept;
		const nlohmann::json chats = UserDataStore::Instance().Value("sessions", "chats");
		if (chats.is_object())
			for (const auto& [conversation, session] : chats.items())
				if (session.is_string())
					kept[conversation] = session.get<std::string>();
		return kept;
	}

	const WorkSession& GUI_RedSquirrelSessions::Active() const
	{
		for (const WorkSession& session : sessions)
			if (session.id == activeId)
				return session;
		return sessions.front();
	}

	bool GUI_RedSquirrelSessions::Known(const std::string& id) const
	{
		return std::any_of(sessions.begin(), sessions.end(), [&id](const WorkSession& session) { return (session.id == id); });
	}

	// A session by hand, named Investigation <n>; the chip's New session button and the session.new action.
	std::string GUI_RedSquirrelSessions::NewSession()
	{
		if (!manualLoaded)
		{
			manual = SavedManual();
			manualLoaded = true;
		}
		std::string name = "Investigation " + std::to_string(manual.size() + 1);
		for (int number = static_cast<int>(manual.size()) + 2; std::find(manual.begin(), manual.end(), name) != manual.end(); ++number)
			name = "Investigation " + std::to_string(number);   // never two of one name
		manual.push_back(name);
		UserDataStore::Instance().SetValue("sessions", "manual", manual);
		sessions.push_back({ "manual:" + name, name, "by hand", "", 0, WorkSession::Kind::Manual,
			1 + static_cast<int>(std::hash<std::string>{}("manual:" + name) % 6) });
		return "manual:" + name;
	}

	void GUI_RedSquirrelSessions::Activate(const std::string& id)
	{
		if (id == activeId)
			return;
		activeId = id;
		UserDataStore::Instance().SetValue("sessions", "active", id);
		if (onSwitch)
			onSwitch(Active());
	}

	void GUI_RedSquirrelSessions::DrawChip(const RedSquirrelTheme& theme)
	{
		const WorkSession& active = Active();
		const Rgba colour = Colour(active.colour);
		const float height = ImGui::GetFrameHeight();
		const float dot = height * 0.30f;
		// At most about 34 characters wide, cut on a character with an ellipsis (the whole name is in the tooltip).
		const std::string label = FitToWidth(active.name, ImGui::CalcTextSize("M").x * 20.0f);
		const float textWidth = ImGui::CalcTextSize(label.c_str()).x;
		const float caretWidth = ImGui::CalcTextSize(ICON_FA_CHEVRON_DOWN).x * 0.8f;
		const float width = height * 0.5f + dot + theme.metrics.Scaled(8.0f) + textWidth + theme.metrics.Scaled(10.0f) + caretWidth + height * 0.45f;
		const ImVec2 at = ImGui::GetCursorScreenPos();
		const bool pressed = ImGui::InvisibleButton("Session##chip", ImVec2(width, height));
		const bool hovered = ImGui::IsItemHovered();
		ImDrawList* list = ImGui::GetWindowDrawList();
		const Rgba fill = Mix(theme.Get(Token::Surface1), colour, hovered ? 0.30f : 0.20f);
		list->AddRectFilled(at, ImVec2(at.x + width, at.y + height), ToU32(fill), height * 0.5f);
		list->AddRect(at, ImVec2(at.x + width, at.y + height), ToU32(Mix(theme.Get(Token::Border), colour, 0.6f)), height * 0.5f);
		float x = at.x + height * 0.5f;
		list->AddCircleFilled(ImVec2(x + dot * 0.5f, at.y + height * 0.5f), dot * 0.5f, ToU32(colour), 16);
		x += dot + theme.metrics.Scaled(8.0f);
		const float textY = at.y + (height - ImGui::GetTextLineHeight()) * 0.5f;
		list->AddText(ImVec2(x, textY), ToU32(theme.Get(Token::Text)), label.c_str());
		x += textWidth + theme.metrics.Scaled(10.0f);
		list->AddText(ImGui::GetFont(), ImGui::GetFontSize() * 0.8f, ImVec2(x, textY + ImGui::GetFontSize() * 0.1f), ToU32(theme.Get(Token::TextMuted)), ICON_FA_CHEVRON_DOWN);
		if (hovered)
		{
			ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
			if (!ImGui::IsPopupOpen("##sessions"))
				ImGui::SetTooltip("Session: %s. Each has its own tabs and history; back and forward stay inside it.", active.name.c_str());
		}
		if (pressed || chooserRequested)
			ImGui::OpenPopup("##sessions");
		chooserRequested = false;
		ImGui::SetNextWindowPos(ImVec2(at.x, at.y + height + theme.metrics.Scaled(4.0f)));
		ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(theme.metrics.Scaled(12.0f), theme.metrics.Scaled(10.0f)));
		if (ImGui::BeginPopup("##sessions"))
		{
			TitleText(theme, "Sessions");
			TextDisabledWrapped("Made on each ADO sync for pull requests you review or opened, and for active local branches.");
			ImGui::Spacing();
			const char* headings[] = { "", "REVIEWING", "YOURS", "BRANCHES", "BY HAND" };
			int lastKind = -1;
			std::string pick;
			for (const WorkSession& session : sessions)
			{
				const int kind = static_cast<int>(session.kind);
				if (kind != lastKind && kind > 0)
				{
					ImGui::Spacing();
					ImGui::TextColored(ToVec4(theme.Get(Token::TextMuted)), "%s", headings[kind]);
				}
				lastKind = kind;
				ImGui::PushID(session.id.c_str());
				const ImVec2 rowAt = ImGui::GetCursorScreenPos();
				const float rowWidth = (std::max)(theme.metrics.Scaled(360.0f), ImGui::CalcTextSize(session.name.c_str()).x + theme.metrics.Scaled(140.0f));
				const float rowHeight = ImGui::GetFrameHeight();
				const bool chosen = session.id == activeId;
				if (ImGui::InvisibleButton((session.name + "##session").c_str(), ImVec2(rowWidth, rowHeight)))
					pick = session.id;
				ImDrawList* rows = ImGui::GetWindowDrawList();
				if (chosen || ImGui::IsItemHovered())
					rows->AddRectFilled(rowAt, ImVec2(rowAt.x + rowWidth, rowAt.y + rowHeight),
						ToU32(chosen ? Mix(theme.Get(Token::Surface1), Colour(session.colour), 0.22f) : theme.Get(Token::Surface2)), theme.metrics.Scaled(6.0f));
				const float y = rowAt.y + (rowHeight - ImGui::GetTextLineHeight()) * 0.5f;
				rows->AddCircleFilled(ImVec2(rowAt.x + theme.metrics.Scaled(12.0f), rowAt.y + rowHeight * 0.5f), dot * 0.5f, ToU32(Colour(session.colour)), 16);
				const ImVec2 detailSize = ImGui::CalcTextSize(session.detail.c_str());
				const float detailX = rowAt.x + rowWidth - detailSize.x - theme.metrics.Scaled(10.0f);
				rows->AddText(ImVec2(detailX, y), ToU32(theme.Get(Token::TextMuted)), session.detail.c_str());
				DrawFittedText(rows, ImVec2(rowAt.x + theme.metrics.Scaled(24.0f), y), ImVec2(detailX - theme.metrics.Scaled(8.0f), rowAt.y + rowHeight), session.name,
					ToU32(theme.Get(Token::Text)));
				ImGui::PopID();
			}
			ImGui::Spacing();
			ImGui::Separator();
			ImGui::Spacing();
			bool startNew = false;
			if (ChipButton(theme, ICON_FA_PLUS "  New session"))
				startNew = true;
			if (startNew)
			{
				ChooseVia(uiCall, "session.new", nlohmann::json::object(), [&] { Activate(NewSession()); });
				ImGui::CloseCurrentPopup();
			}
			else if (!pick.empty())
			{
				ChooseVia(uiCall, "session.switch", { { "session", pick } }, [&] { Activate(pick); });
				ImGui::CloseCurrentPopup();
			}
			ImGui::EndPopup();
		}
		ImGui::PopStyleVar();
	}
}
