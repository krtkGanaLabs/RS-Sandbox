#include "GUI_RedSquirrelAgentCard.h"

#include <algorithm>
#include <array>
#include <cfloat>
#include <cstdio>
#include <map>
#include <set>

#include "GUI_RedSquirrelAgentSend.h"
#include "GUI_RedSquirrelBlocks.h"
#include "GUI_RedSquirrelThemeRuntime.h"
#include "GUI_RedSquirrelWidgets.h"
#include "IconsFontAwesome7.h"
#include "RedSquirrelAgentPacket.h"
#include "RedSquirrelAgentParts.h"
#include "RedSquirrelCapabilities.h"
#include "RedSquirrelColor.h"
#include "RedSquirrelUserData.h"
#include "RedSquirrelWorkState.h"
#include "imgui.h"

namespace redsquirrel
{
	namespace
	{
		constexpr int kSmall = 0;
		constexpr int kLarge = 1;
		constexpr int kCustom = 2;
		constexpr int kRouteClipboard = 0;
		constexpr int kRouteFolder = 1;
		constexpr double kAskWaitSeconds = 25.0;
		constexpr std::size_t kPreviewChars = 6000;
		const char* const kSizeNames[] = { "Small", "Large", "Custom" };
		const char* const kSizeKeys[] = { "small", "large", "custom" };

		struct PageState
		{
			bool loaded = false;
			int size = kSmall;
			std::set<std::string> off;   // the parts of Custom that are switched off, by id
			int route = kRouteClipboard;
			bool goalTest = false;       // pr: the Test template instead of Review
			bool remember = true;
			bool advanced = false;
			int tab = 0;                 // 0 Packet, 1 Route and build
			bool previewOpen = false;
			bool previewDirty = true;
			std::string previewText;
			std::array<char, 512> question{};
			bool touched = false;        // the mouse has been on the buttons: a card that is not eager asks for its packet now
			bool askPending = false;
			double askStarted = 0.0;
			double copiedAt = -100.0;
			std::string toast;
			std::string notice;
			double noticeUntil = 0.0;
			std::string splitKey;
			AgentPacketParts split;
		};

		struct Shown
		{
			bool seen = false;
			std::string page;
			int size = kSmall;
			bool open = false;
			int tab = 0;
			int parts = 0;
			int off = 0;
			int tokens = 0;
			int fullTokens = 0;
			bool remember = true;
			int route = kRouteClipboard;
		};

		struct Dock
		{
			AgentCardOptions options;
			std::string id;
			bool fill = false;
			float width = 0.0f;
		};

		std::map<std::string, PageState>& Pages()
		{
			static std::map<std::string, PageState> pages;
			return pages;
		}

		Shown& LastShown()
		{
			static Shown shown;
			return shown;
		}

		Dock& TheDock()
		{
			static Dock dock;
			return dock;
		}

		int& AskedCount()
		{
			static int asked = 0;
			return asked;
		}

		UiCall& DefaultUiCall()
		{
			static UiCall call;
			return call;
		}

		std::string Kilo(int tokens)
		{
			if (tokens < 1000)
				return std::to_string(tokens);
			char text[32];
			std::snprintf(text, sizeof(text), "%.1fk", static_cast<double>(tokens) / 1000.0);
			return text;
		}

		// ---- what is remembered per page ----------------------------------------------------------------------------------------

		Json PageJson(const PageState& state)
		{
			if (!state.remember)
				return Json{ { "remember", false } };
			Json off = Json::array();
			for (const std::string& id : state.off)
				off.push_back(id);
			return Json{ { "remember", true }, { "size", kSizeKeys[state.size] }, { "off", off },
				{ "route", state.route == kRouteFolder ? "folder" : "clipboard" }, { "goal", state.goalTest ? "test" : "review" } };
		}

		void Save(const std::string& page, const PageState& state)
		{
			UserDataStore::Instance().SetAt("prompts", { "agent_card", "pages", page }, PageJson(state));
		}

		PageState& Page(const std::string& page)
		{
			PageState& state = Pages()[page];
			if (state.loaded)
				return state;
			state.loaded = true;
			try
			{
				const Json saved = UserDataStore::Instance().At("prompts", { "agent_card", "pages", page });
				if (saved.is_object())
				{
					state.remember = saved.value("remember", true);
					if (state.remember)
					{
						const std::string size = saved.value("size", std::string("small"));
						state.size = (size == "large") ? kLarge : (size == "custom") ? kCustom : kSmall;
						if (saved.contains("off") && saved["off"].is_array())
							for (const Json& id : saved["off"])
								if (id.is_string())
									state.off.insert(id.get<std::string>());
						state.route = (saved.value("route", std::string("clipboard")) == "folder") ? kRouteFolder : kRouteClipboard;
						state.goalTest = (saved.value("goal", std::string("review")) == "test");
					}
				}
			}
			catch (const std::exception&)
			{
				// A hand-edited file with a wrong type: the page starts from its defaults.
			}
			return state;
		}

		// The "## " sections of the text now shown, made again only when the text changed.
		void RefreshSplit(PageState& state, const std::string& key, const AgentCopySlot& slot)
		{
			if (!slot.ok || state.splitKey == key)
				return;
			state.splitKey = key;
			state.split = SplitAgentPacket(slot.markdown);
			state.previewDirty = true;
		}

		void SetNotice(PageState& state, const std::string& text, double seconds)
		{
			state.notice = text;
			state.noticeUntil = ImGui::GetTime() + seconds;
		}

		// ---- the parts of the card ----------------------------------------------------------------------------------------------

		struct SplitResult
		{
			bool copy = false;
			bool arrow = false;
		};

		// "Copy to agent · Small · 5.8k" with an arrow at its right end: two items drawn as one button.
		SplitResult SplitButton(const RedSquirrelTheme& theme, const std::string& label, const std::string& tooltip, float width, bool enabled, bool open)
		{
			const Metrics& metrics = theme.metrics;
			const float height = ControlHeight(theme);
			const float arrowWidth = metrics.Scaled(36.0f);
			const float copyWidth = (std::max)(width - arrowWidth, metrics.Scaled(96.0f));
			const ImVec2 at = ImGui::GetCursorScreenPos();
			SplitResult result;
			ImGui::BeginDisabled(!enabled);
			result.copy = ImGui::InvisibleButton((label + "##agentCopy").c_str(), ImVec2(copyWidth, height));
			ImGui::EndDisabled();
			const bool copyHovered = enabled && ImGui::IsItemHovered();
			const float copyHover = HoverAmount(theme, copyHovered);
			if (copyHovered)
			{
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
				ImGui::SetTooltip("%s", tooltip.c_str());
			}
			else if (!enabled && ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
				ImGui::SetTooltip("%s", tooltip.c_str());
			ImGui::SameLine(0.0f, 0.0f);
			result.arrow = ImGui::InvisibleButton("##agentAdvanced", ImVec2(arrowWidth, height));
			const bool arrowHovered = ImGui::IsItemHovered();
			const float arrowHover = HoverAmount(theme, arrowHovered);
			if (arrowHovered)
			{
				ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
				ImGui::SetTooltip(open ? "Hide advanced" : "Advanced");
			}
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			const float rounding = metrics.Scaled(8.0f);
			const float dim = enabled ? 1.0f : 0.55f;
			Rgba copyFill = Mix(theme.Get(Token::Accent), Rgba{ 1.0f, 1.0f, 1.0f, 1.0f }, 0.12f * copyHover);
			copyFill.alpha = dim;
			Rgba arrowFill = Mix(Mix(theme.Get(Token::Accent), Rgba{ 0.0f, 0.0f, 0.0f, 1.0f }, 0.18f), Rgba{ 1.0f, 1.0f, 1.0f, 1.0f }, 0.12f * arrowHover);
			const ImVec2 split(at.x + copyWidth, at.y);
			drawList->AddRectFilled(at, ImVec2(split.x, at.y + height), ToU32(copyFill), rounding, ImDrawFlags_RoundCornersLeft);
			drawList->AddRectFilled(split, ImVec2(split.x + arrowWidth, at.y + height), ToU32(arrowFill), rounding, ImDrawFlags_RoundCornersRight);
			drawList->AddLine(split, ImVec2(split.x, at.y + height), ToU32(Mix(theme.Get(Token::Accent), Rgba{ 0.0f, 0.0f, 0.0f, 1.0f }, 0.35f)));
			const ImU32 text = theme.dark ? ImGui::ColorConvertFloat4ToU32(ImVec4(0.043f, 0.043f, 0.047f, dim)) : ImGui::ColorConvertFloat4ToU32(ImVec4(1.0f, 1.0f, 1.0f, dim));
			const std::string fitted = FitToWidth(label, copyWidth - metrics.Scaled(24.0f));
			const ImVec2 labelSize = ImGui::CalcTextSize(fitted.c_str());
			DrawLoggedText(drawList, ImVec2(at.x + metrics.Scaled(12.0f), at.y + (height - labelSize.y) * 0.5f), text, fitted.c_str());
			const char* const glyph = open ? ICON_FA_CHEVRON_DOWN : ICON_FA_CHEVRON_RIGHT;
			const ImVec2 glyphSize = ImGui::CalcTextSize(glyph);
			DrawLoggedText(drawList, ImVec2(split.x + (arrowWidth - glyphSize.x) * 0.5f, at.y + (height - glyphSize.y) * 0.5f), text, glyph);
			return result;
		}

		PillStyle PartStyle(const RedSquirrelTheme& theme, bool on)
		{
			if (on)
			{
				PillStyle style = TintedPill(theme, Token::Accent, 0.30f);
				style.plainText = true;
				return style;
			}
			PillStyle style;
			style.tone = theme.Get(Token::TextMuted);
			style.fill = 0.0f;
			style.outline = true;
			return style;
		}

		void DrawBar(const RedSquirrelTheme& theme, float fraction)
		{
			const float height = theme.metrics.Scaled(8.0f);
			const float width = (std::max)(ImGui::GetContentRegionAvail().x - ImGui::CalcTextSize("00.0k / 00.0k").x - theme.metrics.Scaled(16.0f), theme.metrics.Scaled(60.0f));
			const ImVec2 at = ImGui::GetCursorScreenPos();
			const float lineHeight = ImGui::GetFrameHeight();
			const ImVec2 min(at.x, at.y + (lineHeight - height) * 0.5f);
			ImDrawList* drawList = ImGui::GetWindowDrawList();
			drawList->AddRectFilled(min, ImVec2(min.x + width, min.y + height), ToU32(theme.Get(Token::Surface2)), height);
			const bool full = fraction >= 1.0f;
			drawList->AddRectFilled(min, ImVec2(min.x + width * (std::clamp)(fraction, 0.0f, 1.0f), min.y + height), ToU32(theme.Get(full ? Token::Warning : Token::Accent)), height);
			ImGui::Dummy(ImVec2(width, lineHeight));
		}

		// One way out of the card: a dot, its name and what it does, and at the right what can be done with it.
		bool RouteRow(const RedSquirrelTheme& theme, const char* id, const char* name, const char* note, bool live, bool chosen, const char* action)
		{
			ImGui::PushID(id);
			const float right = ImGui::GetContentRegionAvail().x;
			const float startX = ImGui::GetCursorPosX();
			ImGui::AlignTextToFramePadding();
			ImGui::TextColored(ToVec4(theme.Get(live ? (chosen ? Token::Success : Token::TextSecondary) : Token::TextMuted)), ICON_FA_CIRCLE);
			ImGui::SameLine();
			ImGui::BeginGroup();
			ImGui::BeginDisabled(!live);
			ImGui::TextUnformatted(name);
			ImGui::EndDisabled();
			const float actionWidth = ImGui::CalcTextSize(action).x + theme.metrics.Scaled(28.0f);
			ImGui::PushTextWrapPos(ImGui::GetCursorPosX() + (std::max)(right - actionWidth - theme.metrics.Scaled(30.0f), theme.metrics.Scaled(80.0f)));
			ImGui::PushStyleColor(ImGuiCol_Text, ToVec4(theme.Get(Token::TextMuted)));
			ImGui::TextUnformatted(note);
			ImGui::PopStyleColor();
			ImGui::PopTextWrapPos();
			ImGui::EndGroup();
			ImGui::SameLine((std::max)(startX + right - actionWidth, ImGui::GetCursorPosX()));
			ImGui::AlignTextToFramePadding();
			const bool clicked = Link(theme, (std::string(action) + "##routeAction").c_str(), action);   // the visible word is its label, so scripts can click it
			ImGui::PopID();
			return clicked;
		}

		bool OpenSettings(const AgentCardOptions& options, const char* page)
		{
			const UiCall& call = options.uiCall ? options.uiCall : DefaultUiCall();
			return (call && call("settings.open", { { "page", page } }));
		}

		// Ask: the Large packet goes into Ask's "In context" list under this page's key, the question into its box.
		void HandToAsk(const AgentCardOptions& options, PageState& state, const AgentCopySlot& large)
		{
			std::string text = large.markdown;
			std::string body;
			std::string contentId;
			if (SplitContentIdLine(text, body, contentId))
				text = body;
			const std::string typed = state.question.data();
			const std::string question = typed.empty() ? options.placeholder : typed;
			const UiCall& call = options.uiCall ? options.uiCall : DefaultUiCall();
			bool prefilled = false;
			if (options.prefill)
			{
				options.prefill(question);
				prefilled = true;
			}
			else if (call && call("ask.prefill", { { "text", question } }))
				prefilled = true;
			if (!prefilled)
				text = "Question: " + question + "\n\n" + text;   // no box to put it in: it travels with the packet
			WorkState& work = WorkState::Instance();
			const std::string key = "agentcard:" + options.page;
			work.RemoveContextCardFor(key);
			work.AddContextCard(options.contextTitle.empty() ? std::string("Agent packet") : options.contextTitle, text, key);
			if (!prefilled && call)
				call("place.open", { { "place", "ask" } });
			++AskedCount();
			SetNotice(state, prefilled ? "Sent to Ask: the Large packet is in its context, your question in the box." : "Sent to Ask: the Large packet and your question are in its context.", 5.0);
			std::fill(state.question.begin(), state.question.end(), '\0');
		}

		void DrawPacketTab(const RedSquirrelTheme& theme, const AgentCardOptions& options, PageState& state, const AgentCopySlot& slot, bool large, int tokens, const std::set<std::string>& off)
		{
			const float labelWidth = theme.metrics.Scaled(72.0f);
			const float gap = ImGui::GetStyle().ItemSpacing.x;
			bool changed = false;

			// Size
			float startX = ImGui::GetCursorPosX();
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("Size");
			ImGui::SameLine(startX + labelWidth);
			int picked = state.size;
			if (SegmentedControl(theme, "##agentSize", kSizeNames, 3, &picked) && picked != state.size)
			{
				state.size = picked;
				state.previewDirty = true;
				changed = true;
			}

			// Parts
			startX = ImGui::GetCursorPosX();
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("Parts");
			ImGui::SameLine(startX + labelWidth);
			if (!slot.ok || state.split.parts.empty())
			{
				if (!slot.error.empty())
					TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "%s", slot.error.c_str());
				else
					TextDisabledWrapped("counting ...");
			}
			else
			{
				const float rightEdge = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
				const float fullWidth = rightEdge - ImGui::GetCursorScreenPos().x;
				const std::size_t total = (std::max)(state.split.Size(), static_cast<std::size_t>(1));
				for (std::size_t index = 0; index < state.split.parts.size(); ++index)
				{
					const AgentPart& part = state.split.parts[index];
					const bool on = (state.size != kCustom) || off.count(part.id) == 0;
					const int partTokens = static_cast<int>(static_cast<double>(slot.tokens) * static_cast<double>(part.text.size()) / static_cast<double>(total));
					const std::string wanted = part.title + "  " + Kilo(partTokens);
					const float padding = theme.metrics.Space(3) * 2.0f;
					const std::string shown = FitToWidth(wanted, fullWidth - padding);
					const float width = ImGui::CalcTextSize(shown.c_str()).x + padding;
					if (index > 0)
					{
						if (ImGui::GetItemRectMax().x + gap + width <= rightEdge)
							ImGui::SameLine(0.0f, gap);
						else
							ImGui::SetCursorPosX(startX + labelWidth);
					}
					if (DrawPill(theme, (shown + "##part" + std::to_string(index)).c_str(), PartStyle(theme, on), width))
					{
						if (state.size != kCustom)
						{
							state.off.clear();   // a switch on Small or Large starts a Custom packet from everything on
							state.size = kCustom;
						}
						if (state.off.erase(part.id) == 0)
							state.off.insert(part.id);
						state.previewDirty = true;
						changed = true;
					}
					if (ImGui::IsItemHovered())
						ImGui::SetTooltip(on ? "In the packet. Click to leave it out." : "Left out. Click to put it back.");
				}
			}

			// Budget
			startX = ImGui::GetCursorPosX();
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("Budget");
			ImGui::SameLine(startX + labelWidth);
			const int limit = slot.budget > 0 ? slot.budget : (large ? 24000 : 6000);
			DrawBar(theme, slot.ok ? static_cast<float>(tokens) / static_cast<float>(limit) : 0.0f);
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("%s / %s", slot.ok ? Kilo(tokens).c_str() : "...", Kilo(limit).c_str());

			// Template
			startX = ImGui::GetCursorPosX();
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("Template");
			ImGui::SameLine(startX + labelWidth);
			if (options.page == "pr")
			{
				static const char* const templates[] = { "Review", "Test" };
				int template_ = state.goalTest ? 1 : 0;
				if (SegmentedControl(theme, "##agentTemplate", templates, 2, &template_) && (template_ == 1) != state.goalTest)
				{
					state.goalTest = (template_ == 1);
					state.splitKey.clear();
					changed = true;
				}
			}
			else
			{
				ImGui::AlignTextToFramePadding();
				TextDisabledWrapped("%s (this page's default)", options.templateName.c_str());
			}
			ImGui::SameLine();
			ImGui::AlignTextToFramePadding();
			if (Link(theme, "##agentPreview", state.previewOpen ? "Hide preview" : "Preview packet"))
				state.previewOpen = !state.previewOpen;

			if (state.previewOpen && slot.ok)
			{
				if (state.previewDirty)
				{
					std::string text = ComposeAgentPacket(state.split, off);
					if (text.size() > kPreviewChars)
					{
						std::size_t cut = kPreviewChars;
						while (cut > 0 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80)
							--cut;
						text = text.substr(0, cut) + "\n...";
					}
					state.previewText = text;
					state.previewDirty = false;
				}
				if (ImGui::BeginChild("##agentPreviewText", ImVec2(0.0f, theme.metrics.Scaled(220.0f)), ImGuiChildFlags_Borders))
				{
					ImGui::PushTextWrapPos(0.0f);
					ImGui::TextUnformatted(state.previewText.c_str());
					ImGui::PopTextWrapPos();
				}
				ImGui::EndChild();
			}

			if (slot.ok)
			{
				ImGui::Spacing();
				ImGui::TextUnformatted(slot.notIncluded.empty() ? "Not included (budget): nothing" : "Not included (budget)");
				for (std::size_t line = 0; line < slot.notIncluded.size() && line < 5; ++line)
					TextDisabledWrapped("- %s", slot.notIncluded[line].c_str());
				if (slot.notIncluded.size() > 5)
					TextDisabledWrapped("- and %zu more", slot.notIncluded.size() - 5);
			}
			if (changed && state.remember)
				Save(options.page, state);
		}

		void DrawRouteTab(const RedSquirrelTheme& theme, const AgentCardOptions& options, PageState& state)
		{
			bool changed = false;
			if (RouteRow(theme, "clipboard", "Clipboard", "You paste it into the approved assistant", true, state.route == kRouteClipboard, state.route == kRouteClipboard ? "Default" : "Use"))
			{
				state.route = kRouteClipboard;
				changed = true;
			}
			GroupSeparator(theme, true);
			if (RouteRow(theme, "folder", "Shared folder", "Writes the packet into RedSquirrel's Share folder and copies the file's path", true, state.route == kRouteFolder, state.route == kRouteFolder ? "Chosen" : "Use"))
			{
				state.route = kRouteFolder;
				changed = true;
			}
			GroupSeparator(theme, true);
			if (RouteRow(theme, "copilot", "GitHub Copilot (MCP)", "Built, off until IT agrees", false, false, "Settings \xE2\x80\xBA"))
				OpenSettings(options, "agents");
			GroupSeparator(theme, true);
			if (RouteRow(theme, "api", "Approved API", "Phase 2, after IT approval", false, false, "Settings \xE2\x80\xBA"))
				OpenSettings(options, "agents");
			GroupSeparator(theme, true);
			if (RouteRow(theme, "local", "Local model", "Phase 2, GPU test machine", false, false, "Settings \xE2\x80\xBA"))
				OpenSettings(options, "local_model");
			ImGui::Spacing();

			if (options.extras.pageRequest)
			{
				bool askPage = RedSquirrelCapabilities::Setting("brief_asks_page") != "off";
				if (SwitchRow(theme, "##agentAskPage", "Ask the agent for an Atlas page",
						askPage ? "The packet asks for the answer as one Markdown page. Import page then opens it in the Atlas." : "A plain packet: the task and what RedSquirrel found.", &askPage))
					RedSquirrelCapabilities::SetSetting("brief_asks_page", askPage ? "on" : "off");
				ImGui::Spacing();
			}

			const float labelWidth = theme.metrics.Scaled(72.0f);
			const float startX = ImGui::GetCursorPosX();
			ImGui::AlignTextToFramePadding();
			ImGui::TextDisabled("Playbook");
			ImGui::SameLine(startX + labelWidth);
			ImGui::AlignTextToFramePadding();
			TextDisabledWrapped("Wrapped by your prompt contexts (headers and footers, Memory)");
			bool remember = state.remember;
			if (ImGui::Checkbox((std::string("Remember for ") + (options.pageLabel.empty() ? options.page : options.pageLabel) + "##agentRemember").c_str(), &remember))
			{
				state.remember = remember;
				changed = true;
			}
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Keeps the size, the parts and the route for this page");
			if (changed)
				Save(options.page, state);
		}

		bool DrawCardBody(const RedSquirrelTheme& theme, const AgentCardOptions& options, PageState& state)
		{
			const bool row = (options.layout == AgentCardLayout::Row);
			const double now = ImGui::GetTime();
			const bool large = (state.size != kSmall);
			const bool goalTest = (options.page == "pr" && state.goalTest);
			static const AgentCopySlot idle;
			const bool wanted = (options.eager || state.advanced || state.touched);
			const AgentCopySlot& slot = wanted ? AgentCopySlotFor(options.cacheId, large, goalTest, options.arguments, options.extras) : idle;
			RefreshSplit(state, options.cacheId + (large ? "|large" : "|small") + (goalTest ? "|test" : "") + "|" + std::to_string(slot.markdown.size()) + "|" + std::to_string(slot.tokens), slot);
			static const std::set<std::string> none;
			const std::set<std::string>& off = (state.size == kCustom) ? state.off : none;
			const std::size_t total = state.split.Size();
			const std::size_t kept = AgentPacketKeptSize(state.split, off);
			int tokens = slot.tokens;
			if (slot.ok && total > 0 && kept < total)
				tokens = static_cast<int>(static_cast<double>(slot.tokens) * static_cast<double>(kept) / static_cast<double>(total));
			bool copied = false;

			if (!row)
			{
				ImGui::AlignTextToFramePadding();
				ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), ICON_FA_CLIPBOARD);
				ImGui::SameLine();
				ImGui::TextUnformatted("Agent");
				const float room = ImGui::GetContentRegionAvail().x;
				for (std::size_t chip = 0; chip < options.chips.size() && chip < 3; ++chip)
					Tag(theme, FitToWidth(options.chips[chip], (std::max)(room * 0.45f, theme.metrics.Scaled(60.0f))).c_str());
				TextDisabledWrapped("Ask about this %s", options.subject.c_str());
			}
			else
			{
				ImGui::AlignTextToFramePadding();
				ImGui::TextColored(ToVec4(theme.Get(Token::Accent)), ICON_FA_CLIPBOARD);
				ImGui::SameLine();
				ImGui::TextUnformatted("Agent");
				ImGui::SameLine();
			}

			const float rowRoom = ImGui::GetContentRegionAvail().x;   // a row shrinks its field and its button in a narrow panel
			const float fieldWidth = (std::clamp)(rowRoom - theme.metrics.Scaled(480.0f), theme.metrics.Scaled(100.0f), theme.metrics.Scaled(220.0f));
			ImGui::SetNextItemWidth(row ? fieldWidth : -FLT_MIN);
			const bool entered = ImGui::InputTextWithHint("##agentAsk", options.placeholder.c_str(), state.question.data(), state.question.size(), ImGuiInputTextFlags_EnterReturnsTrue);
			if (row)
				ImGui::SameLine();
			const bool askClicked = SecondaryButton(theme, "Ask##agentAskButton");
			if (ImGui::IsItemHovered())
				ImGui::SetTooltip("Hands the Large packet to Ask with your question (this page's question when the field is empty)");
			ImGui::SameLine();
			const std::string label = std::string("Copy to agent \xC2\xB7 ") + kSizeNames[state.size] + (slot.ok ? " \xC2\xB7 " + Kilo(tokens) : (wanted ? std::string(" \xC2\xB7 ...") : std::string()));
			const float width = row ? (std::clamp)(rowRoom - fieldWidth - theme.metrics.Scaled(190.0f), theme.metrics.Scaled(200.0f), theme.metrics.Scaled(300.0f)) : ImGui::GetContentRegionAvail().x;
			std::string tip;
			if (slot.ok)
				tip = std::string("Copies the ") + kSizeNames[state.size] + " packet as Markdown for an external agent: " + Kilo(tokens) + " tokens, " + std::to_string(slot.notIncluded.size())
					+ " left out by the budget.\nNothing is sent from here; no keys or tokens.\nRoute: " + (state.route == kRouteFolder ? "Shared folder" : "Clipboard") + ".";
			else if (!slot.error.empty())
				tip = "Nothing to copy: " + slot.error;
			else
				tip = "Copy to agent: counting the tokens ...";
			const ImVec2 buttonsMin = ImGui::GetCursorScreenPos();
			const SplitResult split = SplitButton(theme, label, tip, width, slot.ok, state.advanced);
			if (ImGui::IsMouseHoveringRect(buttonsMin, ImGui::GetItemRectMax()))
				state.touched = true;
			if (AgentSendHasCopy())
			{
				// What the last copy made can go on to an executor ("Send to"): the same chip every Copy to agent button has.
				if (row)
					ImGui::SameLine();
				AgentSendChip(theme);
			}

			if (split.arrow)
				state.advanced = !state.advanced;
			if ((askClicked || entered) && !state.askPending)
			{
				state.askPending = true;
				state.askStarted = now;
			}
			if (split.copy && slot.ok)
			{
				const std::string text = ComposeAgentPacket(state.split, off);
				std::string request;
				if (options.extras.pageRequest && RedSquirrelCapabilities::Setting("brief_asks_page") != "off")
					request = options.extras.pageRequest();
				if (state.route == kRouteFolder)
				{
					const std::string path = AgentCopySaveShared(slot, text, request, options.saveName.empty() ? options.page + "-packet" : options.saveName);
					SetNotice(state, "Saved to " + path + " (the path is on the clipboard)", 6.0);
					state.toast = "Saved to the Share folder";
				}
				else
				{
					AgentCopyPutText(slot, text, request);
					state.toast = "Copied to the clipboard";
				}
				state.copiedAt = now;
				copied = true;
			}
			if (now - state.copiedAt < 2.0)
				Toast(theme, state.toast.c_str(), static_cast<float>(now - state.copiedAt));

			if (state.askPending)
			{
				const AgentCopySlot& packet = AgentCopySlotFor(options.cacheId, true, goalTest, options.arguments, options.extras);
				if (packet.ok)
				{
					HandToAsk(options, state, packet);
					state.askPending = false;
				}
				else if (!packet.error.empty())
				{
					SetNotice(state, "Nothing to ask with: " + packet.error, 6.0);
					state.askPending = false;
				}
				else if (now - state.askStarted > kAskWaitSeconds)
				{
					SetNotice(state, "The packet took too long to build. Try Ask again.", 6.0);
					state.askPending = false;
				}
				else
					TextDisabledWrapped("Building the Large packet for Ask ...");
			}
			if (!slot.ok && !slot.error.empty())
				TextColoredWrapped(ToVec4(theme.Get(Token::Warning)), "Nothing to copy: %s", slot.error.c_str());
			if (now < state.noticeUntil)
				TextDisabledWrapped("%s", state.notice.c_str());

			if (state.advanced)
			{
				ImGui::Spacing();
				bool inCard = true;
				if (row)
					inCard = BeginFlatCard(theme, "##agentAdvancedCard", 0.0f);
				else
					GroupSeparator(theme);
				if (inCard)
				{
					static const char* const tabs[] = { "1 \xC2\xB7 Packet", "2 \xC2\xB7 Route and build" };
					SegmentedControl(theme, "##agentTab", tabs, 2, &state.tab);
					ImGui::Spacing();
					if (state.tab == 0)
						DrawPacketTab(theme, options, state, slot, large, tokens, off);
					else
						DrawRouteTab(theme, options, state);
				}
				if (row)
					EndFlatCard();
			}

			Shown& shown = LastShown();
			shown.seen = true;
			shown.page = options.page;
			shown.size = state.size;
			shown.open = state.advanced;
			shown.tab = state.tab;
			shown.parts = static_cast<int>(state.split.parts.size());
			shown.off = static_cast<int>(off.size());
			shown.tokens = tokens;
			shown.fullTokens = slot.tokens;
			shown.remember = state.remember;
			shown.route = state.route;
			return copied;
		}
	}

	AgentCardOptions AgentCardPage(const std::string& page, const std::string& cacheId, std::function<Json()> arguments)
	{
		AgentCardOptions options;
		options.page = page;
		options.cacheId = cacheId;
		options.arguments = std::move(arguments);
		if (page == "git")
		{
			options.pageLabel = "Git";
			options.subject = "commit";
			options.placeholder = "What did this change?";
			options.templateName = "What changed";
			options.contextTitle = "Git packet";
		}
		else if (page == "pr")
		{
			options.pageLabel = "PR";
			options.subject = "pull request";
			options.placeholder = "What can this change break?";
			options.templateName = "Review";
			options.contextTitle = "PR packet";
		}
		else if (page == "tests")
		{
			options.pageLabel = "Tests";
			options.subject = "report";
			options.placeholder = "Why did this fail, and what first?";
			options.templateName = "Why it failed";
			options.contextTitle = "Tests packet";
		}
		else
		{
			options.page = "code";
			options.pageLabel = "Code";
			options.subject = "code";
			options.placeholder = "What does this do and how does it fit in?";
			options.templateName = "Explain";
			options.contextTitle = "Code packet";
		}
		options.saveName = options.page + "-packet";
		return options;
	}

	bool AgentCard(const RedSquirrelTheme& theme, const char* id, const AgentCardOptions& options)
	{
		if (!RedSquirrelCapabilities::Handoff())
			return false;
		PageState& state = Page(options.page);
		ImGui::PushID(id);
		bool copied = false;
		const bool card = (options.layout == AgentCardLayout::Card);
		const bool open = card ? BeginFlatCard(theme, "##agentCard", 0.0f) : true;
		if (open)
			copied = DrawCardBody(theme, options, state);
		if (card)
			EndFlatCard();
		ImGui::PopID();
		return copied;
	}

	bool BeginAgentCardDock(const RedSquirrelTheme& theme, const char* id, const AgentCardOptions& options, bool fillHeight)
	{
		if (!RedSquirrelCapabilities::Handoff())
			return false;
		const float available = ImGui::GetContentRegionAvail().x;
		if (available < theme.metrics.Scaled(720.0f))
		{
			AgentCardOptions narrow = options;
			narrow.layout = AgentCardLayout::Row;   // too narrow for two columns: the card sits on its own line above the page
			AgentCard(theme, id, narrow);
			return false;
		}
		const bool open = Page(options.page).advanced;
		const float width = (std::min)(theme.metrics.Scaled(open ? 540.0f : 340.0f), available * (open ? 0.55f : 0.38f));
		Dock& dock = TheDock();
		dock.options = options;
		dock.options.layout = AgentCardLayout::Card;
		dock.id = id;
		dock.fill = fillHeight;
		dock.width = width;
		ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
		ImGui::BeginChild((dock.id + "Main").c_str(), ImVec2(available - width - theme.metrics.Space(3), 0.0f),
			fillHeight ? ImGuiChildFlags_None : ImGuiChildFlags_AutoResizeY, ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
		ImGui::PopStyleColor();
		return true;
	}

	void EndAgentCardDock(const RedSquirrelTheme& theme)
	{
		const Dock& dock = TheDock();
		ImGui::EndChild();
		ImGui::SameLine(0.0f, theme.metrics.Space(3));
		if (dock.fill)
		{
			ImGui::PushStyleColor(ImGuiCol_ChildBg, ImVec4(0.0f, 0.0f, 0.0f, 0.0f));
			const bool open = ImGui::BeginChild((dock.id + "Side").c_str(), ImVec2(dock.width, 0.0f), ImGuiChildFlags_None);
			ImGui::PopStyleColor();
			if (open)
				AgentCard(theme, dock.id.c_str(), dock.options);
			ImGui::EndChild();
		}
		else
		{
			// Grows with its content: the card is a flat card of the dock's width.
			const AgentCardOptions& options = dock.options;
			if (RedSquirrelCapabilities::Handoff())
			{
				PageState& state = Page(options.page);
				ImGui::PushID(dock.id.c_str());
				const bool open = BeginFlatCard(theme, "##agentCard", dock.width);
				if (open)
					DrawCardBody(theme, options, state);
				EndFlatCard();
				ImGui::PopID();
			}
		}
	}

	void AgentCardSetUiCall(UiCall call)
	{
		DefaultUiCall() = std::move(call);
	}

	Json AgentCardStateJson()
	{
		Json state = Json::object();
		const Shown& shown = LastShown();
		if (!shown.seen)
			return state;
		state["agent_card_page"] = shown.page;
		state["agent_card_size"] = kSizeKeys[shown.size];
		state["agent_card_open"] = shown.open ? "yes" : "no";
		state["agent_card_tab"] = shown.tab == 0 ? "packet" : "route";
		state["agent_card_parts"] = shown.parts;
		state["agent_card_off"] = shown.off;
		state["agent_card_tokens"] = shown.tokens;
		state["agent_card_full_tokens"] = shown.fullTokens;
		state["agent_card_shrunk"] = (shown.tokens < shown.fullTokens) ? "yes" : "no";
		state["agent_card_remember"] = shown.remember ? "yes" : "no";
		state["agent_card_route"] = shown.route == kRouteFolder ? "folder" : "clipboard";
		state["agent_card_asked"] = AskedCount();
		return state;
	}
}
